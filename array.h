#pragma once

#include "vm.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace alang {

inline constexpr char ARRAY_GLOBAL_NAME[] = "array";

// Native arrays participate in ordinary Object member dispatch while keeping
// their element storage in the host runtime.
struct ArrayObject final : ObjectInstance {
    std::vector<Value> elements;

    explicit ArrayObject(ClassObject* source) : ObjectInstance(source) {}

    ~ArrayObject() override {
        clear();
    }

    void push(const Value& value) {
        Value copy = value.retain_copy();
        try {
            elements.push_back(copy);
        } catch (...) {
            copy.release();
            throw;
        }
    }

    void set(std::size_t index, const Value& value) {
        assert(index < elements.size());
        Value copy = value.retain_copy();
        elements[index].release();
        elements[index] = copy;
    }

    void resize(std::size_t size) {
        if (size < elements.size()) {
            for (std::size_t i = size; i < elements.size(); ++i) {
                elements[i].release();
            }
        }
        elements.resize(size, Value::null());
    }

    void clear() noexcept {
        for (Value& element : elements) element.release();
        elements.clear();
    }
};

inline void array_runtime_error(VM& vm, const std::string& message) {
    vm.error = "ip=" + std::to_string(vm.ip) + ": " + message;
}

inline void add_native_class_member(
    ClassObject& class_value,
    const char* name,
    CFunction function,
    std::size_t arity,
    bool is_method) {
    Value callable = Value::from_c_function(function, arity);
    try {
        if (is_method) {
            class_value.add_method(name, callable.as_closure());
        } else {
            class_value.set_field(name, callable);
        }
    } catch (...) {
        callable.release();
        throw;
    }
    callable.release();
}

inline ArrayObject* array_receiver(VM& vm, const char* method_name) {
    const Value& receiver = vm.stack.local(0);
    if (!receiver.is_instance()) {
        array_runtime_error(
            vm, std::string("array.") + method_name + " receiver must be array");
        return nullptr;
    }
    ArrayObject* array = dynamic_cast<ArrayObject*>(receiver.as_instance());
    if (array == nullptr) {
        array_runtime_error(
            vm, std::string("array.") + method_name + " receiver must be array");
    }
    return array;
}

inline bool array_index(
    VM& vm,
    const char* method_name,
    const Value& value,
    std::size_t size,
    std::size_t& result) {
    if (!value.is_int()) {
        array_runtime_error(
            vm, std::string("array.") + method_name + " index must be int");
        return false;
    }
    const std::int64_t index = value.as_int();
    if (index < 0 || static_cast<std::uint64_t>(index) >= size) {
        array_runtime_error(
            vm, std::string("array.") + method_name + " index out of range");
        return false;
    }
    result = static_cast<std::size_t>(index);
    return true;
}

inline bool array_size_argument(
    VM& vm,
    const Value& value,
    std::size_t& result) {
    if (!value.is_int()) {
        array_runtime_error(vm, "array.resize size must be int");
        return false;
    }
    const std::int64_t size = value.as_int();
    if (size < 0 || static_cast<std::uint64_t>(size) >
            static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        array_runtime_error(vm, "array.resize size must be non-negative");
        return false;
    }
    result = static_cast<std::size_t>(size);
    return true;
}

inline int builtin_array_create(VM& vm) {
    const Value* array_class = vm.find_global(ARRAY_GLOBAL_NAME);
    if (array_class == nullptr || !array_class->is_class()) {
        array_runtime_error(vm, "array class is not registered");
        return 0;
    }
    Value result = Value::from_instance(new ArrayObject(array_class->as_class()));
    vm.stack.set_local(0, result);
    result.release();
    return 1;
}

inline int builtin_array_push(VM& vm) {
    ArrayObject* array = array_receiver(vm, "push");
    if (array == nullptr) return 0;
    array->push(vm.stack.local(1));
    return 0;
}

inline int builtin_array_set(VM& vm) {
    ArrayObject* array = array_receiver(vm, "set");
    if (array == nullptr) return 0;
    std::size_t index = 0;
    if (!array_index(vm, "set", vm.stack.local(1), array->elements.size(), index)) {
        return 0;
    }
    array->set(index, vm.stack.local(2));
    return 0;
}

inline int builtin_array_get(VM& vm) {
    ArrayObject* array = array_receiver(vm, "get");
    if (array == nullptr) return 0;
    std::size_t index = 0;
    if (!array_index(vm, "get", vm.stack.local(1), array->elements.size(), index)) {
        return 0;
    }
    vm.stack.set_local(0, array->elements[index]);
    return 1;
}

inline int builtin_array_size(VM& vm) {
    ArrayObject* array = array_receiver(vm, "size");
    if (array == nullptr) return 0;
    if (array->elements.size() >
        static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        array_runtime_error(vm, "array.size result is too large");
        return 0;
    }
    vm.stack.set_local(
        0, Value(static_cast<std::int64_t>(array->elements.size())));
    return 1;
}

inline int builtin_array_resize(VM& vm) {
    ArrayObject* array = array_receiver(vm, "resize");
    if (array == nullptr) return 0;
    std::size_t size = 0;
    if (!array_size_argument(vm, vm.stack.local(1), size)) return 0;
    array->resize(size);
    return 0;
}

inline int builtin_array_clear(VM& vm) {
    ArrayObject* array = array_receiver(vm, "clear");
    if (array == nullptr) return 0;
    array->clear();
    return 0;
}

inline void register_array(VM& vm) {
    Value array_class = Value::from_class(new ClassObject(ARRAY_GLOBAL_NAME, false));
    try {
        ClassObject& class_value = *array_class.as_class();
        add_native_class_member(
            class_value, "create", builtin_array_create, 0, false);
        add_native_class_member(
            class_value, "push", builtin_array_push, 2, true);
        add_native_class_member(
            class_value, "set", builtin_array_set, 3, true);
        add_native_class_member(
            class_value, "get", builtin_array_get, 2, true);
        add_native_class_member(
            class_value, "size", builtin_array_size, 1, true);
        add_native_class_member(
            class_value, "resize", builtin_array_resize, 2, true);
        add_native_class_member(
            class_value, "clear", builtin_array_clear, 1, true);
        vm.define_global(ARRAY_GLOBAL_NAME, array_class);
    } catch (...) {
        array_class.release();
        throw;
    }
    array_class.release();
}

} // namespace alang
