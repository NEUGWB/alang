#include "alang/type.h"

#include "alang/native.h"
#include "alang/object.h"
#include "alang/thread.h"
#include "alang/vm.h"

#include <cstdint>
#include <stdexcept>
#include <string>

namespace alang {
namespace {

void type_runtime_error(VM& vm, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + std::string(message));
}

int builtin_type(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        type_runtime_error(vm, "type expects 1 argument");
        return 0;
    }

    thread.stack.set_local(0, Value::from_class(vm.type_of(thread.stack.local(0))));
    return 1;
}

template <bool ToInt> int builtin_number_from(VM& vm) {
    NativeCall call(vm, ToInt ? "int.from" : "float.from");
    if (!call.expect_arguments(1)) {
        return 0;
    }

    const Value value = call.argument(0);
    if (value.is_int()) {
        return call.return_value(ToInt ? value : Value(static_cast<double>(value.as_int())));
    }
    if (value.is_string()) {
        const std::string text(value.as_string_view());
        try {
            if constexpr (ToInt) {
                return call.return_value(Value(static_cast<std::int64_t>(std::stoll(text))));
            } else {
                return call.return_value(Value(std::stod(text)));
            }
        } catch (const std::invalid_argument&) {
            return call.error("cannot parse string");
        } catch (const std::out_of_range&) {
            return call.error("string is outside numeric range");
        }
    }
    if (!value.is_float()) {
        return call.error("argument must be int, float or string");
    }
    if constexpr (ToInt) {
        return call.return_value(Value(static_cast<std::int64_t>(value.as_float())));
    } else {
        return call.return_value(value);
    }
}

int set_frozen(VM& vm, bool frozen, std::string_view function_name) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1 || !thread.stack.local(0).is_field_object()) {
        type_runtime_error(vm, std::string(function_name) + " expects 1 object argument");
        return 0;
    }

    thread.stack.local(0).as_field_object()->frozen = frozen;
    return 1;
}

int builtin_freeze(VM& vm) { return set_frozen(vm, true, FREEZE_GLOBAL_NAME); }

int builtin_unfreeze(VM& vm) { return set_frozen(vm, false, UNFREEZE_GLOBAL_NAME); }

int builtin_class_inherits(VM& vm) {
    Thread& thread = *vm.current_thread();
    ClosureObject* closure = thread.current_closure();
    if (closure == nullptr || !closure->is_c_function() || closure->upvalue_count != 1) {
        type_runtime_error(vm, "class inherits field has invalid state");
        return 0;
    }
    if (thread.argument_count() != 1 || !thread.stack.local(0).is_class()) {
        type_runtime_error(vm, "class.inherits expects 1 class argument");
        return 0;
    }

    const Value& source = vm.read_upvalue(*closure->upvalues[0]);
    if (!source.is_class()) {
        type_runtime_error(vm, "class inherits field has invalid state");
        return 0;
    }

    thread.stack.set_local(0, Value(source.as_class()->inherits_from(thread.stack.local(0).as_class())));
    return 1;
}

ClassObject* create_type_class(VM& vm, std::string_view name) {
    return vm.make_class(vm.make_string_value(name), false);
}

void expose_type(VM& vm, std::string_view name, ClassObject* class_value) {
    vm.define_global(name, Value::from_class(class_value));
}

} // namespace

ClassObject* VM::make_class(const StringValue& name, bool newable) {
    auto name_root = gc.root(name.as_value());
    ClassObject* result = allocate<ClassObject>(name, newable);
    auto result_root = gc.root(result);

    const Value capture = Value::from_class(result);
    const Value inherits = make_c_function(builtin_class_inherits, 1, &capture, 1);
    auto inherits_root = gc.root(inherits);
    result->set_field(make_string_value(INHERITS_FIELD_NAME), inherits);
    return result;
}

ClassObject* VM::type_of(const Value& value) const noexcept {
    switch (value.type) {
        case ValueType::Null:
            return null_class;
        case ValueType::Bool:
            return bool_class;
        case ValueType::Int:
            return int_class;
        case ValueType::Float:
            return float_class;
        case ValueType::Function:
            return function_class;
        case ValueType::CFunction:
            return c_function_class;
        case ValueType::ShortString:
        case ValueType::String:
            return string_class;
        case ValueType::Class:
            return class_class;
        case ValueType::Object:
            return value.as_instance()->class_value;
        case ValueType::PlainObject:
            return object_class;
        case ValueType::GCObject:
            return nullptr;
    }
    return nullptr;
}

bool VM::is_instance_of(const Value& value, const ClassObject* class_value) const noexcept {
    if (class_value == object_class && value.is_dynamic_object()) {
        return true;
    }
    const ClassObject* actual = type_of(value);
    return actual != nullptr && actual->inherits_from(class_value);
}

void register_types(VM& vm) {
    vm.null_class = create_type_class(vm, NULL_TYPE_NAME);
    vm.bool_class = create_type_class(vm, BOOL_TYPE_GLOBAL_NAME);
    vm.int_class = create_type_class(vm, INT_TYPE_GLOBAL_NAME);
    vm.float_class = create_type_class(vm, FLOAT_TYPE_GLOBAL_NAME);
    vm.function_class = create_type_class(vm, FUNCTION_TYPE_GLOBAL_NAME);
    vm.c_function_class = create_type_class(vm, C_FUNCTION_TYPE_GLOBAL_NAME);
    if (!vm.c_function_class->set_base(vm.function_class)) {
        throw std::logic_error("failed to establish cfunction type inheritance");
    }
    vm.class_class = create_type_class(vm, CLASS_TYPE_GLOBAL_NAME);
    vm.object_class = create_type_class(vm, OBJECT_TYPE_GLOBAL_NAME);

    register_object(vm);
    set_native_function(vm, *vm.int_class, "from", builtin_number_from<true>, 1);
    set_native_function(vm, *vm.float_class, "from", builtin_number_from<false>, 1);

    ClassObject* type_classes[] = {
        vm.null_class,
        vm.bool_class,
        vm.int_class,
        vm.float_class,
        vm.function_class,
        vm.c_function_class,
        vm.class_class,
        vm.object_class,
    };
    for (ClassObject* class_value : type_classes) {
        class_value->frozen = true;
    }

    expose_type(vm, BOOL_TYPE_GLOBAL_NAME, vm.bool_class);
    expose_type(vm, INT_TYPE_GLOBAL_NAME, vm.int_class);
    expose_type(vm, FLOAT_TYPE_GLOBAL_NAME, vm.float_class);
    expose_type(vm, FUNCTION_TYPE_GLOBAL_NAME, vm.function_class);
    expose_type(vm, C_FUNCTION_TYPE_GLOBAL_NAME, vm.c_function_class);
    expose_type(vm, CLASS_TYPE_GLOBAL_NAME, vm.class_class);
    expose_type(vm, OBJECT_TYPE_GLOBAL_NAME, vm.object_class);
    vm.define_global(TYPE_GLOBAL_NAME, vm.make_c_function(builtin_type, 1));
    vm.define_global(FREEZE_GLOBAL_NAME, vm.make_c_function(builtin_freeze, 1));
    vm.define_global(UNFREEZE_GLOBAL_NAME, vm.make_c_function(builtin_unfreeze, 1));
}

} // namespace alang
