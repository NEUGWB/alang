#include "alang/embed.h"

#include "alang/compiler.h"
#include "alang/object.h"
#include "alang/parser.h"
#include "alang/vm.h"

#include <algorithm>
#include <cassert>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace alang {

// Only pointers are retained here. Scalar values and the full result payload
// belong to CallResult and are never scanned by GC.
struct CallResultObject final : GCLinkedObject {
    std::size_t count;
    Object* objects[1];

    explicit CallResultObject(std::size_t count) : count(count), objects{} { assert(count != 0); }

    static std::size_t extra_size(std::size_t count) {
        if (count == 0 || count - 1 > std::numeric_limits<std::size_t>::max() / sizeof(Object*)) {
            throw std::bad_array_new_length();
        }
        return (count - 1) * sizeof(Object*);
    }

    void trace(GarbageCollector& gc) override {
        for (std::size_t index = 0; index < count; ++index) {
            gc.mark(objects[index]);
        }
    }
};

namespace {

Op arithmetic_op(ArithmeticOperation operation) {
    switch (operation) {
        case ArithmeticOperation::Add:
            return Op::Add;
        case ArithmeticOperation::Subtract:
            return Op::Sub;
        case ArithmeticOperation::Multiply:
            return Op::Mul;
        case ArithmeticOperation::Divide:
            return Op::Div;
        case ArithmeticOperation::IntegerDivide:
            return Op::IDiv;
        case ArithmeticOperation::Modulo:
            return Op::Mod;
    }
    throw std::invalid_argument("unknown arithmetic operation");
}

Op bitwise_op(BitwiseOperation operation) {
    switch (operation) {
        case BitwiseOperation::And:
            return Op::BitAnd;
        case BitwiseOperation::Or:
            return Op::BitOr;
        case BitwiseOperation::Xor:
            return Op::BitXor;
        case BitwiseOperation::ShiftLeft:
            return Op::Shl;
        case BitwiseOperation::ShiftRight:
            return Op::Shr;
    }
    throw std::invalid_argument("unknown bitwise operation");
}

Op unary_op(UnaryOperation operation) {
    switch (operation) {
        case UnaryOperation::Positive:
            return Op::Positive;
        case UnaryOperation::Negative:
            return Op::Negative;
        case UnaryOperation::BitwiseNot:
            return Op::BitNot;
        case UnaryOperation::LogicalNot:
            return Op::Not;
    }
    throw std::invalid_argument("unknown unary operation");
}

Op comparison_op(ComparisonOperation operation) {
    switch (operation) {
        case ComparisonOperation::Equal:
            return Op::Eq;
        case ComparisonOperation::NotEqual:
            return Op::Ne;
        case ComparisonOperation::Less:
            return Op::Lt;
        case ComparisonOperation::LessEqual:
            return Op::Le;
        case ComparisonOperation::Greater:
            return Op::Gt;
        case ComparisonOperation::GreaterEqual:
            return Op::Ge;
    }
    throw std::invalid_argument("unknown comparison operation");
}

} // namespace

CallResult::CallResult(VM& machine, bool success, std::vector<Value> values, Value error)
    : success(success), result_values(std::move(values)), result_error(error) {
    std::size_t object_count = 0;
    const auto count_object = [&](const Value& value) {
        if (value.is_gc_object()) {
            Object* object = value.as_object();
            if (!machine.gc.owns(object)) {
                throw std::invalid_argument("Value object is not owned by this runtime");
            }
            ++object_count;
        }
    };
    for (const Value& value : result_values) {
        count_object(value);
    }
    count_object(result_error);
    if (object_count == 0) {
        return;
    }

    // Helpers may return an otherwise unrooted Value. Protect its GC objects
    // BEFORE allocating the result object, since allocation can GC.
    // RootGuard copies pointers directly from Values into temporary roots.
    auto values_root = machine.gc.root(result_values.data(), result_values.size());
    auto error_root = machine.gc.root(result_error);
    CallResultObject* object = machine.allocate_extra<CallResultObject>(
        CallResultObject::extra_size(object_count), object_count);
    std::size_t index = 0;
    const auto append_object = [&](const Value& value) {
        if (value.is_gc_object()) {
            ::new (static_cast<void*>(object->objects + index++)) Object*(value.as_object());
        }
    };
    for (const Value& value : result_values) {
        append_object(value);
    }
    append_object(result_error);
    assert(index == object_count);
    ++object->root_count;
    owner = &machine;
    result_root = object;
}

CallResult::~CallResult() { release_root(); }

CallResult::CallResult(CallResult&& other) noexcept
    : success(std::exchange(other.success, false)), result_values(std::move(other.result_values)),
      result_error(std::exchange(other.result_error, Value::null())), owner(std::exchange(other.owner, nullptr)),
      result_root(std::exchange(other.result_root, nullptr)) {
    other.result_values.clear();
}

void CallResult::release_root() noexcept {
    if (result_root != nullptr) {
        assert(result_root->root_count != 0);
        --result_root->root_count;
        owner->gc.release_linked(result_root);
        result_root = nullptr;
        owner = nullptr;
    }
}

std::string_view CallResult::error_message() const noexcept {
    if (!result_error.is_instance()) {
        return {};
    }
    const ErrorObject* object = dynamic_cast<const ErrorObject*>(result_error.as_instance());
    return object == nullptr ? std::string_view{} : object->message();
}

std::string CallResult::error_trace() const {
    if (!result_error.is_instance()) {
        return {};
    }
    const ErrorObject* object = dynamic_cast<const ErrorObject*>(result_error.as_instance());
    return object == nullptr ? std::string{} : object->trace_text();
}

Value Runtime::export_value(const Value& value) {
    if (value.is_gc_object() && !machine.gc.owns(value.as_object())) {
        throw std::invalid_argument("Value object is not owned by this runtime");
    }
    machine.retain_host_value(value);
    return value;
}

bool Runtime::owns(const Value& value) const noexcept {
    return !value.is_gc_object() || machine.gc.owns(value.as_object());
}

bool Runtime::idle() const noexcept {
    const Thread* thread = machine.current_thread();
    return thread != nullptr && thread->call_stack.empty() && thread->vararg_count == 0 && thread->stack.fp == 0;
}

Value Runtime::null() const noexcept { return Value::null(); }

Value Runtime::boolean(bool value) const noexcept { return Value(value); }

Value Runtime::integer(std::int64_t value) const noexcept { return Value(value); }

Value Runtime::floating(double value) const noexcept { return Value(value); }

Value Runtime::string(std::string_view value) { return export_value(machine.make_string(value)); }

Value Runtime::c_function(CFunction function, std::size_t arity) {
    if (function == nullptr) {
        throw std::invalid_argument("CFunction must not be null");
    }
    return export_value(machine.make_c_function(function, arity));
}

Value Runtime::c_function(CFunction function, std::size_t arity, const std::vector<Value>& captures) {
    if (function == nullptr) {
        throw std::invalid_argument("CFunction must not be null");
    }
    for (const Value& capture : captures) {
        if (!owns(capture)) {
            throw std::invalid_argument("CFunction capture is not owned by this runtime");
        }
    }
    return export_value(machine.make_c_function(function, arity, captures.data(), captures.size()));
}

Value Runtime::root_value(const Value& value) { return export_value(value); }

void Runtime::release(const Value& value) noexcept { machine.release_host_value(value); }

void Runtime::release_all() noexcept { machine.release_all_host_values(); }

Value Runtime::compile(std::string_view source, std::string_view source_name, bool include_debug_info) {
    Thread& thread = *machine.current_thread();
    if (!idle()) {
        throw std::logic_error("runtime is already executing a call");
    }
    const int stack_size = thread.stack.size();
    try {
        const int slot = machine.loadstring(source, source_name, include_debug_info);
        Value result = export_value(thread.stack.at(slot));
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

Value Runtime::loadfile(std::string_view filename, bool include_debug_info) {
    Thread& thread = *machine.current_thread();
    if (!idle()) {
        throw std::logic_error("runtime is already executing a call");
    }
    const int stack_size = thread.stack.size();
    try {
        const int slot = machine.loadfile(filename, include_debug_info);
        Value result = export_value(thread.stack.at(slot));
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

void Runtime::save_bytecode_file(const Value& chunk, std::string_view filename) {
    if (!idle()) {
        throw std::logic_error("runtime is already executing a call");
    }
    if (!owns(chunk)) {
        throw std::invalid_argument("chunk is not owned by this runtime");
    }
    Thread& thread = *machine.current_thread();
    const int stack_size = thread.stack.size();
    try {
        thread.stack.push(chunk);
        machine.save_bytecode_file(stack_size, filename);
        thread.stack.truncate(stack_size);
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

Value Runtime::load_bytecode_file(std::string_view filename) {
    Thread& thread = *machine.current_thread();
    if (!idle()) {
        throw std::logic_error("runtime is already executing a call");
    }
    const int stack_size = thread.stack.size();
    try {
        const int slot = machine.load_bytecode_file(filename);
        Value result = export_value(thread.stack.at(slot));
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::failure(std::string_view message) {
    return CallResult(machine, false, {}, Value::from_instance(machine.make_error(message)));
}

CallResult Runtime::failure(Thread& thread, std::string_view fallback, bool clear_error) {
    if (thread.error.empty()) {
        return failure(fallback);
    }
    CallResult result(machine, false, {}, thread.error.as_value());
    if (clear_error) {
        thread.clear_error();
    }
    return result;
}

CallResult Runtime::call(const Value& function, const std::vector<Value>& arguments) {
    if (!owns(function)) {
        return failure("call target is not owned by this runtime");
    }
    for (const Value& argument : arguments) {
        if (!owns(argument)) {
            return failure("call argument is not owned by this runtime");
        }
    }
    if (arguments.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return failure("too many call arguments");
    }

    Thread& thread = *machine.current_thread();
    if (!idle()) {
        return failure("runtime is already executing a call");
    }
    thread.clear_error();
    const int stack_size = thread.stack.size();

    try {
        thread.stack.push(function);
        for (const Value& argument : arguments) {
            thread.stack.push(argument);
        }
        if (!machine.call(stack_size, static_cast<int>(arguments.size()))) {
            CallResult result = failure(thread, "call failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        std::vector<Value> values;
        values.reserve(static_cast<std::size_t>(thread.stack.size() - stack_size));
        for (int i = stack_size; i < thread.stack.size(); ++i) {
            values.push_back(thread.stack.at(i));
        }
        CallResult result(machine, true, std::move(values));
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::arithmetic(ArithmeticOperation operation, const Value& left, const Value& right) {
    if (!owns(left) || !owns(right)) {
        return failure("arithmetic operand is not owned by this runtime");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    try {
        Value value = Value::null();
        if (!machine.arithmetic(arithmetic_op(operation), left, right, value)) {
            CallResult result = failure(thread, "arithmetic operation failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        CallResult result(machine, true, {value});
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::bitwise(BitwiseOperation operation, const Value& left, const Value& right) {
    if (!owns(left) || !owns(right)) {
        return failure("bitwise operand is not owned by this runtime");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    try {
        Value value = Value::null();
        if (!machine.bitwise(bitwise_op(operation), left, right, value)) {
            CallResult result = failure(thread, "bitwise operation failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        CallResult result(machine, true, {value});
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::unary(UnaryOperation operation, const Value& operand) {
    if (!owns(operand)) {
        return failure("unary operand is not owned by this runtime");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    try {
        Value value = Value::null();
        if (!machine.unary(unary_op(operation), operand, value)) {
            CallResult result = failure(thread, "unary operation failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        CallResult result(machine, true, {value});
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::compare(ComparisonOperation operation, const Value& left, const Value& right) {
    if (!owns(left) || !owns(right)) {
        return failure("comparison operand is not owned by this runtime");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    try {
        Value value = Value::null();
        if (!machine.compare(comparison_op(operation), left, right, value)) {
            CallResult result = failure(thread, "comparison operation failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        CallResult result(machine, true, {value});
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::call_member(const Value& receiver, std::string_view name, const std::vector<Value>& arguments) {
    if (!owns(receiver)) {
        return failure("method receiver is not owned by this runtime");
    }
    for (const Value& argument : arguments) {
        if (!owns(argument)) {
            return failure("method argument is not owned by this runtime");
        }
    }

    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    const StringValue member_name = machine.make_string_value(name);
    auto name_root = machine.gc.root(member_name.as_value());
    try {
        Value callable = Value::null();
        bool pass_receiver = false;
        if (!machine.resolve_member_call(receiver, member_name, callable, pass_receiver)) {
            CallResult result = failure(thread, "member call failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        auto callable_root = machine.gc.root(callable);
        if (!pass_receiver) {
            return call(callable, arguments);
        }
        std::vector<Value> method_arguments;
        method_arguments.reserve(arguments.size() + 1);
        method_arguments.push_back(receiver);
        method_arguments.insert(method_arguments.end(), arguments.begin(), arguments.end());
        return call(callable, method_arguments);
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

Value Runtime::create_class(std::string_view name, bool newable) {
    const StringValue class_name = machine.make_string_value(name);
    auto name_root = machine.gc.root(class_name.as_value());
    return export_value(Value::from_class(machine.make_class(class_name, newable)));
}

Value Runtime::create_class(std::string_view name, const Value& base, bool newable) {
    if (!owns(base) || !base.is_class()) {
        throw std::invalid_argument("base must be a class owned by this runtime");
    }
    const StringValue class_name = machine.make_string_value(name);
    auto name_root = machine.gc.root(class_name.as_value());
    ClassObject* class_object = machine.make_class(class_name, newable);
    if (!class_object->set_base(base.as_class())) {
        throw std::invalid_argument("invalid or cyclic base class");
    }
    return export_value(Value::from_class(class_object));
}

bool Runtime::set_method(const Value& class_value, std::string_view name, const Value& function) {
    if (!owns(class_value) || !class_value.is_class() || !owns(function) || !function.is_function()) {
        return false;
    }
    ClassObject* class_object = class_value.as_class();
    if (class_object->frozen) {
        return false;
    }
    const StringValue method_name = machine.make_string_value(name);
    class_object->set_method(method_name, function.as_closure());
    return true;
}

Value Runtime::new_instance(const Value& class_value) {
    if (!owns(class_value) || !class_value.is_class() || !class_value.as_class()->can_use_new()) {
        return Value::null();
    }
    return export_value(Value::from_instance(machine.allocate<ObjectInstance>(class_value.as_class())));
}

Value Runtime::create_object() { return export_value(Value::from_plain_object(machine.allocate<PlainObject>())); }

std::optional<Value> Runtime::global(std::string_view name) {
    const Value* value = machine.find_global(name);
    return value == nullptr ? std::nullopt : std::optional<Value>(export_value(*value));
}

void Runtime::set_global(std::string_view name, const Value& value) {
    if (!owns(value)) {
        throw std::invalid_argument("global value is not owned by this runtime");
    }
    machine.define_global(name, value);
}

std::optional<Value> Runtime::member(const Value& receiver, std::string_view name) {
    if (!owns(receiver)) {
        return std::nullopt;
    }
    if (receiver.is_dynamic_object()) {
        FieldObject* object = receiver.as_dynamic_object();
        if (const Value* field = object->find_field(name)) {
            return export_value(*field);
        }
        return std::nullopt;
    }
    if (receiver.is_class()) {
        Value member_value = Value::null();
        return receiver.as_class()->find_class_member(name, member_value)
                   ? std::optional<Value>(export_value(member_value))
                   : std::nullopt;
    }
    return std::nullopt;
}

std::optional<Value> Runtime::member(const Value& receiver, const Value& key) {
    if (!owns(receiver) || !owns(key)) {
        return std::nullopt;
    }
    if (key.is_string()) {
        return member(receiver, key.as_string_view());
    }
    if (receiver.is_dynamic_object()) {
        const Value* field = receiver.as_dynamic_object()->find_field(key);
        return field == nullptr ? std::nullopt : std::optional<Value>(export_value(*field));
    }
    if (receiver.is_class()) {
        const Value* field = receiver.as_class()->find_field(key);
        return field == nullptr ? std::nullopt : std::optional<Value>(export_value(*field));
    }
    return std::nullopt;
}

bool Runtime::assign(const Value& receiver, std::string_view name, const Value& value) {
    if (!owns(receiver) || !owns(value)) {
        return false;
    }
    const StringValue member_name = machine.make_string_value(name);
    if (receiver.is_dynamic_object()) {
        FieldObject* object = receiver.as_dynamic_object();
        return object->set_field(member_name, value);
    }
    if (receiver.is_class()) {
        return receiver.as_class()->set_field(member_name, value);
    }
    return false;
}

bool Runtime::assign(const Value& receiver, const Value& key, const Value& value) {
    if (!owns(receiver) || !owns(key) || !owns(value)) {
        return false;
    }
    if (receiver.is_dynamic_object()) {
        return receiver.as_dynamic_object()->set_field(key, value);
    }
    if (receiver.is_class()) {
        return receiver.as_class()->set_field(key, value);
    }
    return false;
}

std::optional<Value> Runtime::find_field(const Value& receiver, const Value& key) {
    if (!owns(receiver) || !receiver.is_field_object() || !owns(key)) {
        return std::nullopt;
    }
    const Value* field = receiver.as_field_object()->find_field(key);
    return field == nullptr ? std::nullopt : std::optional<Value>(export_value(*field));
}

std::optional<Value> Runtime::find_field(const Value& receiver, std::string_view name) {
    if (!owns(receiver) || !receiver.is_field_object()) {
        return std::nullopt;
    }
    const Value* field = receiver.as_field_object()->find_field(name);
    return field == nullptr ? std::nullopt : std::optional<Value>(export_value(*field));
}

bool Runtime::has_field(const Value& receiver, const Value& key) const {
    return owns(receiver) && receiver.is_field_object() && owns(key) &&
           receiver.as_field_object()->find_field(key) != nullptr;
}

bool Runtime::has_field(const Value& receiver, std::string_view name) const {
    return owns(receiver) && receiver.is_field_object() && receiver.as_field_object()->find_field(name) != nullptr;
}

bool Runtime::erase_field(const Value& receiver, const Value& key) {
    return owns(receiver) && receiver.is_field_object() && owns(key) && receiver.as_field_object()->erase_field(key);
}

bool Runtime::erase_field(const Value& receiver, std::string_view name) {
    const Value key = machine.make_string(name);
    auto key_root = machine.gc.root(key);
    return erase_field(receiver, key);
}

Value Runtime::field_keys(const Value& receiver) {
    if (!owns(receiver)) {
        throw std::invalid_argument("field object is not owned by this runtime");
    }
    return export_value(alang::field_keys(machine, receiver));
}

Value Runtime::field_items(const Value& receiver) {
    if (!owns(receiver)) {
        throw std::invalid_argument("field object is not owned by this runtime");
    }
    return export_value(alang::field_items(machine, receiver));
}

CallResult Runtime::get_member(const Value& receiver, std::string_view name) {
    const Value key = machine.make_string(name);
    auto key_root = machine.gc.root(key);
    return get_member(receiver, key);
}

CallResult Runtime::get_member(const Value& receiver, const Value& key) {
    if (!owns(receiver) || !owns(key)) {
        return failure("member operand is not owned by this runtime");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    try {
        Value value = Value::null();
        if (!machine.get_member(receiver, key, value)) {
            CallResult result = failure(thread, "member access failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        CallResult result(machine, true, {value});
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::set_member(const Value& receiver, std::string_view name, const Value& value) {
    const Value key = machine.make_string(name);
    auto key_root = machine.gc.root(key);
    return set_member(receiver, key, value);
}

CallResult Runtime::set_member(const Value& receiver, const Value& key, const Value& value) {
    if (!owns(receiver) || !owns(key) || !owns(value)) {
        return failure("member operand is not owned by this runtime");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    try {
        if (!machine.set_member(receiver, key, value)) {
            CallResult result = failure(thread, "member assignment failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        CallResult result(machine, true);
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

Value Runtime::type_of(const Value& value) {
    if (!owns(value)) {
        return Value::null();
    }
    return export_value(Value::from_class(machine.type_of(value)));
}

bool Runtime::is_instance_of(const Value& value, const Value& class_value) const {
    return owns(value) && owns(class_value) && class_value.is_class() &&
           machine.is_instance_of(value, class_value.as_class());
}

bool Runtime::is_error(const Value& value) const noexcept { return owns(value) && machine.is_error(value); }

bool Runtime::is_thread(const Value& value) const noexcept {
    return owns(value) && value.is_instance() && dynamic_cast<const Thread*>(value.as_instance()) != nullptr;
}

bool Runtime::freeze(const Value& value) {
    if (!owns(value) || !value.is_field_object()) {
        return false;
    }
    value.as_field_object()->frozen = true;
    return true;
}

bool Runtime::unfreeze(const Value& value) {
    if (!owns(value) || !value.is_field_object()) {
        return false;
    }
    value.as_field_object()->frozen = false;
    return true;
}

Value Runtime::make_error(std::string_view message) {
    return export_value(Value::from_instance(machine.make_error(message)));
}

Value Runtime::current_thread() { return export_value(Value::from_instance(machine.current_thread())); }

Value Runtime::create_thread(const Value& function) {
    if (!owns(function) || !function.is_function()) {
        return Value::null();
    }
    Thread* thread = machine.create_thread(function);
    return thread == nullptr ? Value::null() : export_value(Value::from_instance(thread));
}

CallResult Runtime::run_thread(const Value& thread_value, const std::vector<Value>& arguments) {
    if (!owns(thread_value) || !thread_value.is_instance()) {
        return failure("thread is not owned by this runtime");
    }
    Thread* target = dynamic_cast<Thread*>(thread_value.as_instance());
    if (target == nullptr || target->owner != &machine) {
        return failure("value is not a thread owned by this runtime");
    }
    for (const Value& argument : arguments) {
        if (!owns(argument)) {
            return failure("thread argument is not owned by this runtime");
        }
    }
    if (arguments.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return failure("too many thread arguments");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }
    if (target->state != ThreadState::Ready && target->state != ThreadState::Suspended) {
        return failure("thread must be ready or suspended");
    }
    if (target->state == ThreadState::Suspended && !arguments.empty()) {
        return failure("resuming a suspended thread does not accept arguments");
    }

    Thread& caller = *machine.current_thread();
    const int caller_stack_size = caller.stack.size();
    if (target->state == ThreadState::Ready) {
        try {
            target->stack.reserve(static_cast<int>(arguments.size()));
            for (const Value& argument : arguments) {
                target->stack.push(argument);
            }
        } catch (...) {
            target->stack.truncate(0);
            throw;
        }
    }

    try {
        int result_count = 0;
        if (!machine.run(target, result_count)) {
            caller.stack.truncate(caller_stack_size);
            return failure(*target, "thread execution failed", false);
        }
        std::vector<Value> values;
        values.reserve(static_cast<std::size_t>(result_count));
        for (int i = 0; i < result_count; ++i) {
            values.push_back(caller.stack.at(caller_stack_size + i));
        }
        CallResult result(machine, true, std::move(values));
        caller.stack.truncate(caller_stack_size);
        return result;
    } catch (...) {
        caller.stack.truncate(caller_stack_size);
        throw;
    }
}

CallResult Runtime::prepare_iterator(const Value& iterable) {
    if (!owns(iterable)) {
        return failure("iterable is not owned by this runtime");
    }
    if (!idle()) {
        return failure("runtime is already executing a call");
    }

    Thread& thread = *machine.current_thread();
    thread.clear_error();
    const int stack_size = thread.stack.size();
    try {
        Value iterator = Value::null();
        Value callable = Value::null();
        if (!machine.prepare_iterator(iterable, iterator, callable)) {
            CallResult result = failure(thread, "iterator preparation failed");
            thread.stack.truncate(stack_size);
            return result;
        }
        CallResult result(machine, true, {iterator, callable});
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::iterator_next(const Value& iterator, const Value& callable) {
    if (!owns(iterator) || !owns(callable)) {
        return failure("iterator value is not owned by this runtime");
    }
    if (!callable.is_function()) {
        return failure("iterator callable must be a function");
    }
    if (iterator.is_function()) {
        return call(callable);
    }
    return call(callable, {iterator});
}

void Runtime::set_input(std::FILE* input) { machine.set_input(input); }

void Runtime::set_output(std::FILE* output) { machine.set_output(output); }

void Runtime::set_error_output(std::FILE* output) { machine.set_error_output(output); }

void Runtime::collect_garbage() { machine.gc.collect(); }

} // namespace alang
