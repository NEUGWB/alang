#include "value.h"

#include <limits>

namespace alang {

Value Value::from_string(StringObject* s) noexcept { return from_object(s, ValueType::String); }

Value Value::from_string(std::string_view string) {
    // '\0' 是短字符串的长度终止符；包含内嵌零字节时仍使用堆字符串。
    if (string.size() <= SHORT_STRING_CAPACITY && string.find('\0') == std::string_view::npos) {
        Value value;
        value.type = ValueType::ShortString;
        std::memset(value.payload, 0, sizeof(value.payload));
        if (!string.empty()) {
            std::memcpy(value.payload, string.data(), string.size());
        }
        return value;
    }
    return from_string(new StringObject(std::string(string)));
}

std::string_view Value::as_string_view() const noexcept {
    assert(is_string());
    if (is_short_string()) {
        return std::string_view(payload);
    }
    return as_string()->data;
}

ObjectInstance::~ObjectInstance() {
    release_value_fields(fields);
    class_value->release();
}

UpvalueObject::~UpvalueObject() {
    if (state == State::Closed) {
        closed.release();
        closed.~Value();
    }
}

void UpvalueObject::close(const Value& value) {
    assert(is_open());
    Value copy = value.retain_copy();
    new (&closed) Value(copy);
    state = State::Closed;
}

void UpvalueObject::set_closed(const Value& value) {
    assert(!is_open());
    Value copy = value.retain_copy();
    closed.release();
    closed = copy;
}

ClosureObject::~ClosureObject() {
    for (UpvalueObject* upvalue : upvalues) {
        upvalue->release();
    }
}

void ClosureObject::add_upvalue(UpvalueObject* upvalue) {
    upvalue->retain();
    upvalues.push_back(upvalue);
}

void set_value_field(ValueFields& fields, const std::string& name, const Value& value) {
    if (Value* field = find_value_field(fields, name)) {
        Value copy = value.retain_copy();
        field->release();
        *field = copy;
        return;
    }
    fields.emplace(name, value.retain_copy());
}

void release_value_fields(ValueFields& fields) noexcept {
    for (auto& field : fields)
        field.second.release();
}

Value string_size_member(const Value& receiver, const char*& out_error) {
    out_error = nullptr;
    const std::size_t size = receiver.as_string_view().size();
    if (size > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        out_error = "string size does not fit in int";
        return Value::null();
    }
    return Value(static_cast<std::int64_t>(size));
}

Value string_sub_member(const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count < 1 || argument_count > 2) {
        out_error = "string.sub expects 1 or 2 arguments";
        return Value::null();
    }
    if (!arguments[0].is_int() || (argument_count == 2 && !arguments[1].is_int())) {
        out_error = "string.sub indices must be int";
        return Value::null();
    }

    const std::string_view string = receiver.as_string_view();
    if (string.size() > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        out_error = "string size does not fit in int";
        return Value::null();
    }
    const std::int64_t length = static_cast<std::int64_t>(string.size());
    const auto relative_index = [length](std::int64_t index) noexcept { return index < 0 ? length + index : index; };

    std::int64_t first = relative_index(arguments[0].as_int());
    std::int64_t last = argument_count == 2 ? relative_index(arguments[1].as_int()) : length - 1;
    if (first < 0)
        first = 0;
    if (last >= length)
        last = length - 1;

    out_error = nullptr;
    if (first > last || last < 0 || first >= length) {
        return Value::from_string("");
    }
    const std::size_t offset = static_cast<std::size_t>(first);
    const std::size_t count = static_cast<std::size_t>(last - first + 1);
    return Value::from_string(string.substr(offset, count));
}

const MemberDefinition& member_definition(ValueType type) noexcept {
    switch (type) {
        case ValueType::ShortString:
        case ValueType::String:
            return STRING_MEMBERS;
        case ValueType::Null:
        case ValueType::Bool:
        case ValueType::Int:
        case ValueType::Float:
        case ValueType::Function:
        case ValueType::CFunction:
        case ValueType::Bytes:
        case ValueType::Class:
        case ValueType::Object:
            return EMPTY_MEMBERS;
    }
    return EMPTY_MEMBERS;
}

const FieldDefinition* find_field(const MemberDefinition& definition, std::string_view name) noexcept {
    for (std::size_t i = 0; i < definition.field_count; ++i) {
        if (definition.fields[i].name == name) {
            return &definition.fields[i];
        }
    }
    return nullptr;
}

const MethodDefinition* find_method(const MemberDefinition& definition, std::string_view name) noexcept {
    for (std::size_t i = 0; i < definition.method_count; ++i) {
        if (definition.methods[i].name == name) {
            return &definition.methods[i];
        }
    }
    return nullptr;
}

const char* type_name(ValueType t) noexcept {
    switch (t) {
        case ValueType::Null:
            return "null";
        case ValueType::Bool:
            return "bool";
        case ValueType::Int:
            return "int";
        case ValueType::Float:
            return "float";
        case ValueType::Function:
            return "function";
        case ValueType::CFunction:
            return "cfunction";
        case ValueType::ShortString:
        case ValueType::String:
            return "string";
        case ValueType::Bytes:
            return "bytes";
        case ValueType::Class:
            return "class";
        case ValueType::Object:
            return "object";
    }
    return "unknown";
}

ClassObject::~ClassObject() {
    release_value_fields(fields);
    for (auto& method : methods) {
        method.second->release();
    }
}

void ClassObject::add_method(std::string name, ClosureObject* closure) {
    assert(closure != nullptr);
    closure->retain();
    const auto result = methods.emplace(std::move(name), closure);
    if (!result.second) {
        result.first->second->release();
        result.first->second = closure;
    }
}

ClosureObject* ClassObject::find_method(const std::string& name) const {
    const auto found = methods.find(name);
    return found == methods.end() ? nullptr : found->second;
}

Value* ClassObject::find_field(const std::string& name) { return find_value_field(fields, name); }

const Value* ClassObject::find_field(const std::string& name) const { return find_value_field(fields, name); }

void ClassObject::set_field(const std::string& name, const Value& value) { set_value_field(fields, name, value); }

Value Value::from_function(ClosureObject* closure) noexcept {
    assert(closure != nullptr);
    const ValueType type = closure->is_c_function() ? ValueType::CFunction : ValueType::Function;
    return from_object(static_cast<Object*>(closure), type);
}

Value Value::from_function(std::uint64_t entry, std::size_t arity) {
    return from_function(new ClosureObject(entry, arity));
}

Value Value::from_c_function(CFunction function, std::size_t arity) {
    return from_function(new ClosureObject(function, arity));
}

ClosureObject* Value::as_closure() const noexcept {
    assert(is_function());
    return static_cast<ClosureObject*>(as_object());
}

std::uint64_t Value::as_function() const noexcept {
    assert(is_bytecode_function());
    return as_closure()->entry;
}

CFunction Value::as_c_function() const noexcept {
    assert(is_c_function());
    return as_closure()->c_function;
}
} // namespace alang
