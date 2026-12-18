#include "alang/embed.h"

#include "alang/compiler.h"
#include "alang/parser.h"
#include "alang/vm.h"

#include <limits>
#include <stdexcept>
#include <utility>

namespace alang {

namespace detail {

struct RuntimeState {
    VM vm;
};

struct RootNode {
    std::shared_ptr<RuntimeState> owner;
    Value value = Value::null();

    RootNode(std::shared_ptr<RuntimeState> owner, const Value& value) : owner(std::move(owner)), value(value) {
        this->owner->vm.add_host_root(&this->value);
    }

    ~RootNode() { owner->vm.remove_host_root(&value); }
};

} // namespace detail

namespace {

const Value& checked_value(const Handle& handle) {
    if (!handle.valid()) {
        throw std::logic_error("invalid alang handle");
    }
    return handle.value();
}

} // namespace

ValueType Handle::type() const { return checked_value(*this).type; }

bool Handle::is_null() const { return checked_value(*this).is_null(); }

bool Handle::is_function() const { return checked_value(*this).is_function(); }

bool Handle::is_class() const { return checked_value(*this).is_class(); }

bool Handle::is_object() const { return checked_value(*this).is_dynamic_object(); }

bool Handle::is_string() const { return checked_value(*this).is_string(); }

bool Handle::is_error() const {
    const Value& source = checked_value(*this);
    return source.is_instance() && dynamic_cast<const ErrorObject*>(source.as_instance()) != nullptr;
}

bool Handle::as_bool() const { return checked_value(*this).as_bool(); }

std::int64_t Handle::as_int() const { return checked_value(*this).as_int(); }

double Handle::as_float() const { return checked_value(*this).as_float(); }

std::string_view Handle::as_string() const { return checked_value(*this).as_string_view(); }

const Value& Handle::value() const {
    if (root == nullptr) {
        throw std::logic_error("invalid alang handle");
    }
    return root->value;
}

std::string_view CallResult::error_message() const noexcept {
    if (!error.valid() || !error.value().is_instance()) {
        return {};
    }
    const ErrorObject* object = dynamic_cast<const ErrorObject*>(error.value().as_instance());
    return object == nullptr ? std::string_view{} : object->message();
}

std::string CallResult::error_trace() const {
    if (!error.valid() || !error.value().is_instance()) {
        return {};
    }
    const ErrorObject* object = dynamic_cast<const ErrorObject*>(error.value().as_instance());
    return object == nullptr ? std::string{} : object->trace_text();
}

Runtime::Runtime() : state(std::make_shared<detail::RuntimeState>()) {}

Handle Runtime::make_handle(const Value& value) { return Handle(std::make_shared<detail::RootNode>(state, value)); }

bool Runtime::owns(const Handle& value) const noexcept { return value.root != nullptr && value.root->owner == state; }

Handle Runtime::null() { return make_handle(Value::null()); }

Handle Runtime::boolean(bool value) { return make_handle(Value(value)); }

Handle Runtime::integer(std::int64_t value) { return make_handle(Value(value)); }

Handle Runtime::floating(double value) { return make_handle(Value(value)); }

Handle Runtime::string(std::string_view value) { return make_handle(state->vm.make_string(value)); }

Handle Runtime::c_function(CFunction function, std::size_t arity) {
    if (function == nullptr) {
        throw std::invalid_argument("CFunction must not be null");
    }
    return make_handle(state->vm.make_c_function(function, arity));
}

Handle Runtime::compile(std::string_view source) {
    Thread& thread = *state->vm.current_thread();
    if (!thread.call_stack.empty() || thread.vararg_count != 0 || thread.stack.fp != 0) {
        throw std::logic_error("runtime is already executing a call");
    }
    const int stack_size = thread.stack.size();
    try {
        const int slot = state->vm.loadstring(source);
        Handle result = make_handle(thread.stack.at(slot));
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::failure(std::string_view message) {
    CallResult result;
    result.error = make_handle(Value::from_instance(state->vm.make_error(message)));
    return result;
}

CallResult Runtime::call(const Handle& function, const std::vector<Handle>& arguments) {
    if (!owns(function)) {
        return failure("call target is not owned by this runtime");
    }
    for (const Handle& argument : arguments) {
        if (!owns(argument)) {
            return failure("call argument is not owned by this runtime");
        }
    }
    if (arguments.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return failure("too many call arguments");
    }

    VM& machine = state->vm;
    Thread& thread = *machine.current_thread();
    if (!thread.call_stack.empty() || thread.vararg_count != 0 || thread.stack.fp != 0) {
        return failure("runtime is already executing a call");
    }
    thread.clear_error();
    const int stack_size = thread.stack.size();
    thread.stack.push(function.value());
    for (const Handle& argument : arguments) {
        thread.stack.push(argument.value());
    }

    CallResult result;
    try {
        if (!machine.call(stack_size, static_cast<int>(arguments.size()))) {
            result.error = make_handle(thread.error.as_value());
            thread.clear_error();
            thread.stack.truncate(stack_size);
            return result;
        }
        result.succeeded = true;
        result.values.reserve(static_cast<std::size_t>(thread.stack.size() - stack_size));
        for (int i = stack_size; i < thread.stack.size(); ++i) {
            result.values.push_back(make_handle(thread.stack.at(i)));
        }
        thread.stack.truncate(stack_size);
        return result;
    } catch (...) {
        thread.stack.truncate(stack_size);
        throw;
    }
}

CallResult Runtime::call_method(const Handle& receiver, std::string_view name, const std::vector<Handle>& arguments) {
    if (!owns(receiver)) {
        return failure("method receiver is not owned by this runtime");
    }
    for (const Handle& argument : arguments) {
        if (!owns(argument)) {
            return failure("method argument is not owned by this runtime");
        }
    }

    const Value& receiver_value = receiver.value();
    if (receiver_value.is_dynamic_object()) {
        FieldObject* object = receiver_value.as_dynamic_object();
        ObjectInstance* instance = receiver_value.is_instance() ? receiver_value.as_instance() : nullptr;
        ClosureObject* method = instance == nullptr ? nullptr : instance->find_method(name);
        const Value* field = object->find_field(name);
        Value callable = Value::null();
        bool pass_receiver = false;
        if (field != nullptr) {
            if (!field->is_function()) {
                return failure("member is not callable");
            }
            callable = *field;
            pass_receiver = method != nullptr;
        } else if (method != nullptr) {
            callable = Value::from_function(method);
            pass_receiver = true;
        } else {
            return failure("object has no such method");
        }

        Handle function = make_handle(callable);
        if (!pass_receiver) {
            return call(function, arguments);
        }
        std::vector<Handle> method_arguments;
        method_arguments.reserve(arguments.size() + 1);
        method_arguments.push_back(receiver);
        method_arguments.insert(method_arguments.end(), arguments.begin(), arguments.end());
        return call(function, method_arguments);
    }

    if (receiver_value.is_class()) {
        Value callable = Value::null();
        if (!receiver_value.as_class()->find_class_member(name, callable)) {
            return failure("class has no such member");
        }
        if (!callable.is_function()) {
            return failure("class member is not callable");
        }
        return call(make_handle(callable), arguments);
    }

    ClassObject* type = state->vm.type_of(receiver_value);
    ClosureObject* method = type->find_method(name);
    if (method == nullptr) {
        return failure("value has no such method");
    }
    std::vector<Handle> method_arguments;
    method_arguments.reserve(arguments.size() + 1);
    method_arguments.push_back(receiver);
    method_arguments.insert(method_arguments.end(), arguments.begin(), arguments.end());
    return call(make_handle(Value::from_function(method)), method_arguments);
}

Handle Runtime::create_class(std::string_view name, const Handle& base, bool newable) {
    if (base.valid() && (!owns(base) || !base.value().is_class())) {
        throw std::invalid_argument("base must be a class owned by this runtime");
    }
    const StringValue class_name = state->vm.make_string_value(name);
    auto name_root = state->vm.gc.root(class_name.as_value());
    ClassObject* class_object = state->vm.make_class(class_name, newable);
    if (base.valid() && !class_object->set_base(base.value().as_class())) {
        throw std::invalid_argument("invalid or cyclic base class");
    }
    return make_handle(Value::from_class(class_object));
}

bool Runtime::add_method(const Handle& class_value, std::string_view name, const Handle& function) {
    if (!owns(class_value) || !class_value.value().is_class() || !owns(function) || !function.value().is_function()) {
        return false;
    }
    ClassObject* class_object = class_value.value().as_class();
    if (class_object->frozen) {
        return false;
    }
    const StringValue method_name = state->vm.make_string_value(name);
    class_object->add_method(method_name, function.value().as_closure());
    return true;
}

Handle Runtime::new_instance(const Handle& class_value) {
    if (!owns(class_value) || !class_value.value().is_class() || !class_value.value().as_class()->can_use_new()) {
        return {};
    }
    return make_handle(Value::from_instance(state->vm.allocate<ObjectInstance>(class_value.value().as_class())));
}

Handle Runtime::create_object() { return make_handle(Value::from_plain_object(state->vm.allocate<PlainObject>())); }

Handle Runtime::global(std::string_view name) {
    const Value* value = state->vm.find_global(name);
    return value == nullptr ? Handle{} : make_handle(*value);
}

void Runtime::set_global(std::string_view name, const Handle& value) {
    if (!owns(value)) {
        throw std::invalid_argument("global value is not owned by this runtime");
    }
    state->vm.define_global(name, value.value());
}

Handle Runtime::member(const Handle& receiver, std::string_view name) {
    if (!owns(receiver)) {
        return {};
    }
    const Value& value = receiver.value();
    if (value.is_dynamic_object()) {
        FieldObject* object = value.as_dynamic_object();
        if (const Value* field = object->find_field(name)) {
            return make_handle(*field);
        }
        return {};
    }
    if (value.is_class()) {
        Value member_value = Value::null();
        return value.as_class()->find_class_member(name, member_value) ? make_handle(member_value) : Handle{};
    }
    return {};
}

bool Runtime::set_member(const Handle& receiver, std::string_view name, const Handle& value) {
    if (!owns(receiver) || !owns(value)) {
        return false;
    }
    const StringValue member_name = state->vm.make_string_value(name);
    if (receiver.value().is_dynamic_object()) {
        FieldObject* object = receiver.value().as_dynamic_object();
        return object->set_field(member_name, value.value());
    }
    if (receiver.value().is_class()) {
        return receiver.value().as_class()->set_field(member_name, value.value());
    }
    return false;
}

void Runtime::set_input(std::FILE* input) { state->vm.set_input(input); }

void Runtime::set_output(std::FILE* output) { state->vm.set_output(output); }

void Runtime::set_error_output(std::FILE* output) { state->vm.set_error_output(output); }

void Runtime::collect_garbage() { state->vm.gc.collect(); }

VM& Runtime::vm() noexcept { return state->vm; }

const VM& Runtime::vm() const noexcept { return state->vm; }

} // namespace alang
