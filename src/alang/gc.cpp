#include "alang/gc.h"

#include "alang/vm.h"
#include "alang/slot_buffer_object.h"

#include <algorithm>
#include <cassert>
#include <limits>

namespace alang {

namespace {

int slot_count(std::size_t count) {
    if (count > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::bad_array_new_length();
    }
    return static_cast<int>(count);
}

} // namespace

GarbageCollector::RootGuard::RootGuard(GarbageCollector& collector, Object* object)
    : RootGuard(collector, &object, object != nullptr ? 1 : 0) {}

GarbageCollector::RootGuard::RootGuard(GarbageCollector& collector, Object* const* objects, std::size_t count)
    : collector(collector), base(collector.temporary_roots.size()), count(count) {
    reserve_slots();
    for (std::size_t index = 0; index < count; ++index) {
        append(objects[index]);
    }
}

GarbageCollector::RootGuard::RootGuard(GarbageCollector& collector, const Value* values, std::size_t count)
    : collector(collector), base(collector.temporary_roots.size()), count(count) {
    reserve_slots();
    for (std::size_t index = 0; index < count; ++index) {
        append(values[index].is_gc_object() ? values[index].as_object() : nullptr);
    }
}

void GarbageCollector::RootGuard::reserve_slots() {
    if (count == 0) {
        return;
    }
    const std::size_t maximum = static_cast<std::size_t>(std::numeric_limits<int>::max());
    if (count > maximum - base) {
        throw std::bad_array_new_length();
    }
    // Reserve before appending so a constructor cannot leave partial roots behind.
    collector.temporary_roots.reserve(static_cast<int>(base + count));
}

void GarbageCollector::RootGuard::append(Object* object) {
    collector.temporary_roots.push_back(object);
    if (object != nullptr) {
        if (GCLinkedObject* linked = object->as_linked_object()) {
            ++linked->root_count;
        }
    }
}

GarbageCollector::RootGuard::~RootGuard() {
    if (count != 0) {
        assert(static_cast<std::size_t>(collector.temporary_roots.size()) == base + count);
        for (std::size_t index = base; index < base + count; ++index) {
            if (Object* object = collector.temporary_roots[index]) {
                if (GCLinkedObject* linked = object->as_linked_object()) {
                    assert(linked->root_count != 0);
                    --linked->root_count;
                }
            }
        }
        collector.temporary_roots.truncate(static_cast<int>(base));
    }
}

GarbageCollector::~GarbageCollector() {
    for (Object* object : objects) {
        destroy(object);
    }
    for (GCLinkedObject* object = first_linked; object != nullptr;) {
        GCLinkedObject* next = object->gc_next;
        destroy(object);
        object = next;
    }
}

void GarbageCollector::destroy(Object* object) noexcept {
    // The virtual destructor dispatches to the concrete type before freeing
    // the whole allocation, including any trailing storage.
    object->~Object();
    ::operator delete(object);
}

bool GarbageCollector::owns(const Object* object) const noexcept {
    if (object == nullptr) {
        return false;
    }
    if (!objects.empty() && std::find(objects.begin(), objects.end(), object) != objects.end()) {
        return true;
    }
    for (const GCLinkedObject* linked = first_linked; linked != nullptr; linked = linked->gc_next) {
        if (linked == object) {
            return true;
        }
    }
    return false;
}

void GarbageCollector::link_object(GCLinkedObject* object) noexcept {
    object->gc_next = first_linked;
    if (first_linked != nullptr) {
        first_linked->gc_previous = object;
    }
    first_linked = object;
    ++linked_count;
}

void GarbageCollector::unlink_object(GCLinkedObject* object) noexcept {
    if (object->gc_previous != nullptr) {
        object->gc_previous->gc_next = object->gc_next;
    } else {
        first_linked = object->gc_next;
    }
    if (object->gc_next != nullptr) {
        object->gc_next->gc_previous = object->gc_previous;
    }
    --linked_count;
}

void GarbageCollector::release_linked(GCLinkedObject* object) noexcept {
    if (object == nullptr || object->root_count != 0) {
        return;
    }
    assert(!is_collecting);
    unlink_object(object);
    allocated_byte_count -= object->gc_size;
    destroy(object);
}

void GarbageCollector::collect_if_needed(std::size_t allocation_size) {
    if (is_collecting || (allocated_byte_count < collection_threshold &&
                             allocation_size <= collection_threshold - allocated_byte_count)) {
        return;
    }
    collect();

    // A single large allocation can exceed the threshold even after a sweep.
    // Reserve headroom for the incoming object now, so the next small
    // allocation does not immediately trigger another full collection.
    const std::size_t maximum = std::numeric_limits<std::size_t>::max();
    const std::size_t projected_live =
        allocation_size > maximum - allocated_byte_count ? maximum : allocated_byte_count + allocation_size;
    if (projected_live >= collection_threshold) {
        collection_threshold = projected_live > maximum / 2 ? maximum : projected_live * 2;
    }
}

void GarbageCollector::collect() {
    if (is_collecting) {
        return;
    }

    gray.truncate(0);
    weak_fields.truncate(0);
    gray.reserve(slot_count(object_count()));
    is_collecting = true;
    try {
        trace_roots();
        trace_references();
        process_weak_fields();
        sweep();
        weak_fields.truncate(0);
        is_collecting = false;
    } catch (...) {
        for (Object* object : objects) {
            object->gc_marked = false;
        }
        for (GCLinkedObject* object = first_linked; object != nullptr; object = object->gc_next) {
            object->gc_marked = false;
        }
        gray.truncate(0);
        weak_fields.truncate(0);
        is_collecting = false;
        throw;
    }

    const std::size_t doubled_live = allocated_byte_count > std::numeric_limits<std::size_t>::max() / 2
                                         ? std::numeric_limits<std::size_t>::max()
                                         : allocated_byte_count * 2;
    if (collection_threshold < INITIAL_THRESHOLD) {
        // Tests and hosts may force an immediate collection with threshold 0.
        collection_threshold = INITIAL_THRESHOLD;
    }
    if (doubled_live >= collection_threshold) {
        collection_threshold = collection_threshold > std::numeric_limits<std::size_t>::max() / 2
                                   ? std::numeric_limits<std::size_t>::max()
                                   : collection_threshold * 2;
    } else if (collection_threshold > INITIAL_THRESHOLD && doubled_live < collection_threshold / 2) {
        // Reduce only one step per collection. A small live set should not
        // collapse a previously useful threshold in a single sweep.
        collection_threshold = std::max(INITIAL_THRESHOLD, collection_threshold / 2);
    }
}

void GarbageCollector::mark(const Value& value) {
    if (value.is_gc_object()) {
        mark(value.as_object());
    }
}

void GarbageCollector::mark(const StringValue& value) { mark(value.as_value()); }

void GarbageCollector::mark(Object* object) {
    if (object == nullptr || object->gc_marked) {
        return;
    }
    object->gc_marked = true;
    gray.push_back(object);
}

void GarbageCollector::mark(const ValueFields& fields) {
    fields.trace(*this);
}

void GarbageCollector::register_weak_fields(FieldObject* object) { weak_fields.push_back(object); }

void GarbageCollector::trace_roots() {
    if (vm.compiling_unit != nullptr) {
        vm.compiling_unit->trace(*this);
    }
    mark(vm.globals);
    vm.imported_modules.trace(*this);
    for (const StringValue& directory : vm.import_directories) {
        mark(directory);
    }
    mark(vm.null_class);
    mark(vm.bool_class);
    mark(vm.int_class);
    mark(vm.float_class);
    mark(vm.function_class);
    mark(vm.c_function_class);
    mark(vm.string_class);
    mark(vm.class_class);
    mark(vm.object_class);
    mark(vm.array_class);
    mark(vm.thread_class);
    mark(vm.error_class);
    mark(vm.main_thread);
    mark(vm.current_thread());
    for (const Value& value : vm.retained_host_values) {
        mark(value);
    }
    for (GCLinkedObject* object = first_linked; object != nullptr; object = object->gc_next) {
        if (object->root_count != 0) {
            mark(object);
        }
    }
    for (Object* object : temporary_roots) {
        mark(object);
    }
}

void GarbageCollector::trace_references() {
    while (!gray.empty()) {
        Object* object = gray.back();
        gray.pop_back();
        object->trace(*this);
    }
}

void GarbageCollector::process_weak_fields() {
    // A live key makes its value reachable. That value may in turn make a key
    // in another weak table reachable, so repeat until marking reaches a fixed point.
    for (;;) {
        for (FieldObject* object : weak_fields) {
            if (!object->has_weak_keys() || object->has_weak_values()) {
                continue;
            }
            for (const ValueMapEntry& entry : object->fields) {
                if (!entry.first.is_weakly_collectable() || entry.first.as_object()->gc_marked) {
                    mark(entry.second);
                }
            }
        }
        if (gray.empty()) {
            break;
        }
        trace_references();
    }

    // Remove entries before sweep: hashing or inspecting a dead key after
    // sweep would dereference freed storage (notably for heap strings).
    for (FieldObject* object : weak_fields) {
        for (const ValueMapEntry& entry : object->fields) {
            const bool dead_key = object->has_weak_keys() && entry.first.is_weakly_collectable() &&
                                  !entry.first.as_object()->gc_marked;
            const bool dead_value = object->has_weak_values() && entry.second.is_weakly_collectable() &&
                                    !entry.second.as_object()->gc_marked;
            if (dead_key || dead_value) {
                object->fields.erase(entry.first);
            }
        }
    }
}

void GarbageCollector::sweep() {
    if (!objects.empty()) {
        const auto first_dead = std::remove_if(objects.begin(), objects.end(), [this](Object* object) {
            if (object->gc_marked) {
                object->gc_marked = false;
                return false;
            }

            allocated_byte_count -= object->gc_size;
            destroy(object);
            return true;
        });
        objects.truncate(static_cast<int>(first_dead - objects.begin()));
    }
    for (GCLinkedObject* object = first_linked; object != nullptr;) {
        GCLinkedObject* next = object->gc_next;
        if (object->gc_marked) {
            object->gc_marked = false;
        } else {
            unlink_object(object);
            allocated_byte_count -= object->gc_size;
            destroy(object);
        }
        object = next;
    }
}

} // namespace alang
