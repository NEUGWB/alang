#include "alang/gc.h"

#include "alang/vm.h"

#include <algorithm>
#include <cassert>
#include <limits>

namespace alang {

GarbageCollector::RootGuard::RootGuard(GarbageCollector& collector, Object* object)
    : collector(collector), object(object) {
    collector.push_temporary_root(object);
}

GarbageCollector::RootGuard::~RootGuard() { collector.pop_temporary_root(object); }

GarbageCollector::~GarbageCollector() {
    for (Object* object : objects) {
        delete object;
    }
}

void GarbageCollector::collect_if_needed(std::size_t allocation_size) {
    if (is_collecting || (allocated_byte_count < collection_threshold &&
                             allocation_size <= collection_threshold - allocated_byte_count)) {
        return;
    }
    collect();
}

void GarbageCollector::collect() {
    if (is_collecting) {
        return;
    }

    gray.clear();
    gray.reserve(objects.size());
    is_collecting = true;
    try {
        trace_roots();
        trace_references();
        sweep();
        compact_stacks();
        is_collecting = false;
    } catch (...) {
        for (Object* object : objects) {
            object->gc_marked = false;
        }
        gray.clear();
        is_collecting = false;
        throw;
    }

    const std::size_t doubled = allocated_byte_count > std::numeric_limits<std::size_t>::max() / 2
                                    ? std::numeric_limits<std::size_t>::max()
                                    : allocated_byte_count * 2;
    collection_threshold = std::max(INITIAL_THRESHOLD, doubled);
}

void GarbageCollector::mark(const Value& value) {
    if (value.is_object()) {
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
    for (const auto& field : fields) {
        mark(field.first);
        mark(field.second);
    }
}

void GarbageCollector::push_temporary_root(Object* object) {
    if (object != nullptr) {
        temporary_roots.push_back(object);
    }
}

void GarbageCollector::pop_temporary_root(Object* object) noexcept {
    if (object == nullptr) {
        return;
    }
    assert(!temporary_roots.empty() && temporary_roots.back() == object);
    temporary_roots.pop_back();
}

void GarbageCollector::trace_roots() {
    mark(vm.host_unit);
    mark(vm.globals);
    mark(vm.thread_class);
    mark(vm.main_thread);
    mark(vm.current_thread());
    for (const Value* value : vm.host_roots) {
        if (value != nullptr) {
            mark(*value);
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

void GarbageCollector::sweep() {
    const auto first_dead = std::remove_if(objects.begin(), objects.end(), [this](Object* object) {
        if (object->gc_marked) {
            object->gc_marked = false;
            return false;
        }

        allocated_byte_count -= object->gc_size;
        delete object;
        return true;
    });
    objects.erase(first_dead, objects.end());
}

void GarbageCollector::compact_stacks() noexcept {
    for (Object* object : objects) {
        if (Thread* thread = dynamic_cast<Thread*>(object)) {
            // A running CFunction may keep short-lived references to argument
            // slots. Never relocate a stack while any call frame is active;
            // idle stacks can be compacted without invalidating such views.
            if (thread->execution_depth == 0 && thread->current_closure == nullptr && thread->call_stack.empty() &&
                thread->stack.fp == 0) {
                thread->stack.shrink_if_sparse();
            }
        }
    }
}

} // namespace alang
