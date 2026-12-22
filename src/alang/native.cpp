#include "alang/native.h"

#include "alang/vm.h"

#include <limits>
#include <stdexcept>
#include <string>

namespace alang {

int native_error(VM& vm, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + std::string(message));
    return 0;
}

NativeCall::NativeCall(VM& vm, std::string_view name) : vm(vm), thread(*vm.current_thread()), name(name) {}

std::size_t NativeCall::argument_count() const noexcept { return thread.argument_count(); }

Value NativeCall::argument(std::size_t index) const {
    return index < argument_count() ? thread.stack.local(static_cast<int>(index)) : Value::null();
}

Value NativeCall::capture(std::size_t index) const {
    ClosureObject* closure = thread.current_closure();
    if (closure == nullptr || !closure->is_c_function() || index >= closure->upvalue_count) {
        throw std::out_of_range("native capture index out of range");
    }
    return vm.read_upvalue(*closure->upvalues[index]);
}

void NativeCall::set_capture(std::size_t index, const Value& value) {
    ClosureObject* closure = thread.current_closure();
    if (closure == nullptr || !closure->is_c_function() || index >= closure->upvalue_count) {
        throw std::out_of_range("native capture index out of range");
    }
    vm.write_upvalue(*closure->upvalues[index], value);
}

bool NativeCall::expect_arguments(std::size_t count) { return expect_arguments(count, count); }

bool NativeCall::expect_arguments(std::size_t minimum, std::size_t maximum) {
    if (argument_count() >= minimum && argument_count() <= maximum) {
        return true;
    }
    std::string expected = std::to_string(minimum);
    if (minimum != maximum) {
        expected += ".." + std::to_string(maximum);
    }
    error("expects " + expected + " arguments");
    return false;
}

bool NativeCall::expect_type(std::size_t index, ValueType type) {
    const Value value = argument(index);
    if (value.type == type || (type == ValueType::String && value.is_string()) ||
        (type == ValueType::Function && value.is_function())) {
        return true;
    }
    error("argument " + std::to_string(index) + " must be " + type_name(type));
    return false;
}

FieldObject* NativeCall::field_object(std::size_t index) {
    const Value value = argument(index);
    if (!value.is_field_object()) {
        error("argument " + std::to_string(index) + " must have object fields");
        return nullptr;
    }
    return value.as_field_object();
}

int NativeCall::error(std::string_view message) {
    return native_error(vm, std::string(name) + " " + std::string(message));
}

void NativeCall::set_result(std::size_t index, const Value& value) {
    if (index >= static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::out_of_range("native result index out of range");
    }
    thread.stack.set_local(static_cast<int>(index), value);
}

int NativeCall::return_value(const Value& value) {
    set_result(0, value);
    return 1;
}

int NativeCall::return_values(std::initializer_list<Value> values) {
    std::size_t index = 0;
    for (const Value& value : values) {
        set_result(index++, value);
    }
    return static_cast<int>(index);
}

bool set_native_function(VM& vm, FieldObject& owner, std::string_view name, CFunction function, std::size_t arity,
    const Value* captures, std::size_t capture_count) {
    if (owner.frozen) {
        return false;
    }
    auto owner_root = vm.gc.root(&owner);
    const Value callable = vm.make_c_function(function, arity, captures, capture_count);
    auto callable_root = vm.gc.root(callable);
    return owner.set_field(vm.make_string_value(name), callable);
}

bool set_native_method(VM& vm, ClassObject& owner, std::string_view name, CFunction function, std::size_t arity,
    const Value* captures, std::size_t capture_count) {
    if (owner.frozen) {
        return false;
    }
    auto owner_root = vm.gc.root(&owner);
    const Value callable = vm.make_c_function(function, arity, captures, capture_count);
    auto callable_root = vm.gc.root(callable);
    owner.set_method(vm.make_string_value(name), callable.as_closure());
    return true;
}

} // namespace alang
