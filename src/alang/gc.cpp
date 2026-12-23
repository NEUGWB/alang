#include "alang/gc.h"

#include "alang/vm.h"

#include <algorithm>
#include <cassert>
#include <limits>

namespace alang {

GarbageCollector::RootGuard::RootGuard(GarbageCollector& collector, Object* object)
    : RootGuard(collector, &object, object != nullptr ? 1 : 0) {}

GarbageCollector::RootGuard::RootGuard(GarbageCollector& collector, Object* const* objects, std::size_t count)
    : collector(collector), base(collector.temporary_roots.size()), count(count) {
    if (count != 0) {
        collector.temporary_roots.insert(collector.temporary_roots.end(), objects, objects + count);
    }
}

GarbageCollector::RootGuard::~RootGuard() {
    if (count != 0) {
        assert(collector.temporary_roots.size() == base + count);
        collector.temporary_roots.resize(base);
    }
}

GarbageCollector::~GarbageCollector() {
    for (Object* object : objects) {
        delete object;
    }
}

bool GarbageCollector::owns(const Object* object) const noexcept {
    return object != nullptr && std::find(objects.begin(), objects.end(), object) != objects.end();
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
    for (const auto& field : fields) {
        mark(field.first);
        mark(field.second);
    }
}

void GarbageCollector::trace_roots() {
    mark(vm.host_unit);
    mark(vm.globals);
    for (const auto& module : vm.imported_modules) {
        mark(module.second);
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
    mark(vm.thread_class);
    mark(vm.error_class);
    mark(vm.main_thread);
    mark(vm.current_thread());
    for (const Value* value : vm.host_roots) {
        if (value != nullptr) {
            mark(*value);
        }
    }
    for (const Value& value : vm.retained_host_values) {
        mark(value);
    }
    for (Object* object : vm.call_result_roots) {
        mark(object);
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

} // namespace alang
