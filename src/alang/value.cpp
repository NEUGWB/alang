#include "alang/value.h"

#include "alang/gc.h"
#include "alang/vm.h"

#include <limits>

namespace alang {

Value Value::from_string(StringObject* s) noexcept { return from_object(s, ValueType::String); }

StringValue VM::make_string_value(std::string_view string) {
    // '\0' 是短字符串的长度终止符；包含内嵌零字节时仍使用堆字符串。
    if (string.size() <= Value::SHORT_STRING_CAPACITY && string.find('\0') == std::string_view::npos) {
        Value value = Value::null();
        value.type = ValueType::ShortString;
        std::memset(value.payload, 0, sizeof(value.payload));
        if (!string.empty()) {
            std::memcpy(value.payload, string.data(), string.size());
        }
        return StringValue::from_value(value);
    }
    return StringValue::from_value(Value::from_string(allocate_extra<StringObject>(string.size(), string)));
}

Value VM::make_string(std::string_view string) { return make_string_value(string).as_value(); }

std::string_view Value::as_string_view() const noexcept {
    assert(is_string());
    if (is_short_string()) {
        return std::string_view(payload);
    }
    return as_string()->view();
}

void ObjectInstance::trace(GarbageCollector& collector) {
    collector.mark(class_value);
    collector.mark(fields);
}

UpvalueObject::~UpvalueObject() {
    if (state == State::Closed) {
        closed.~Value();
    }
}

void UpvalueObject::trace(GarbageCollector& collector) {
    if (is_open()) {
        collector.mark(open.thread);
    } else {
        collector.mark(closed);
    }
}

void UpvalueObject::close(const Value& value) {
    assert(is_open());
    new (&closed) Value(value);
    state = State::Closed;
}

void UpvalueObject::set_closed(const Value& value) {
    assert(!is_open());
    closed = value;
}

void ClosureObject::trace(GarbageCollector& collector) {
    collector.mark(unit);
    for (std::size_t i = 0; i < upvalue_count; ++i) {
        collector.mark(upvalues[i]);
    }
}

Value* find_value_field(ValueFields& fields, std::string_view name) {
    for (auto& field : fields) {
        if (field.first == name) {
            return &field.second;
        }
    }
    return nullptr;
}

const Value* find_value_field(const ValueFields& fields, std::string_view name) {
    for (const auto& field : fields) {
        if (field.first == name) {
            return &field.second;
        }
    }
    return nullptr;
}

void set_value_field(ValueFields& fields, const StringValue& name, const Value& value) {
    if (Value* field = find_value_field(fields, name)) {
        *field = value;
        return;
    }
    fields.emplace(name, value);
}

Value string_size_member(VM&, const Value& receiver, const char*& out_error) {
    out_error = nullptr;
    const std::size_t size = receiver.as_string_view().size();
    if (size > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        out_error = "string size does not fit in int";
        return Value::null();
    }
    return Value(static_cast<std::int64_t>(size));
}

Value string_sub_member(VM& vm, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count < 1 || argument_count > 2) {
        out_error = "string.sub expects 1 or 2 arguments";
        return Value::null();
    }
    if (!arguments[0].is_int() || (argument_count == 2 && !arguments[1].is_int())) {
        out_error = "string.sub indices must be int";
        return Value::null();
    }

    // Keep inline short-string storage stable if constructing the result
    // triggers GC or otherwise changes the VM stack allocation.
    const Value receiver_copy = receiver;
    const std::string_view string = receiver_copy.as_string_view();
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
        return vm.make_string("");
    }
    const std::size_t offset = static_cast<std::size_t>(first);
    const std::size_t count = static_cast<std::size_t>(last - first + 1);
    return vm.make_string(string.substr(offset, count));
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

void ClassObject::trace(GarbageCollector& collector) {
    collector.mark(class_name);
    collector.mark(base);
    collector.mark(fields);
    for (auto& method : methods) {
        collector.mark(method.first);
        collector.mark(method.second);
    }
}

bool ClassObject::set_base(ClassObject* value) noexcept {
    if (value == nullptr || base != nullptr || value->inherits_from(this)) {
        return false;
    }
    base = value;
    return true;
}

bool ClassObject::inherits_from(const ClassObject* value) const noexcept {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (current == value) {
            return true;
        }
    }
    return false;
}

bool ClassObject::can_use_new() const noexcept {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (!current->newable) {
            return false;
        }
    }
    return true;
}

void ClassObject::add_method(const StringValue& name, ClosureObject* closure) {
    assert(closure != nullptr);
    const auto result = methods.emplace(name, closure);
    if (!result.second) {
        result.first->second = closure;
    }
}

ClosureObject* ClassObject::find_method(const StringValue& name) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        const auto found = current->methods.find(name);
        if (found != current->methods.end()) {
            return found->second;
        }
    }
    return nullptr;
}

ClosureObject* ClassObject::find_method(std::string_view name) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        for (const auto& method : current->methods) {
            if (method.first == name) {
                return method.second;
            }
        }
    }
    return nullptr;
}

bool ClassObject::find_class_member(const StringValue& name, Value& result) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const Value* field = find_value_field(current->fields, name)) {
            result = *field;
            return true;
        }
        const auto method = current->methods.find(name);
        if (method != current->methods.end()) {
            result = Value::from_function(method->second);
            return true;
        }
    }
    return false;
}

bool ClassObject::find_class_member(std::string_view name, Value& result) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const Value* field = find_value_field(current->fields, name)) {
            result = *field;
            return true;
        }
        for (const auto& method : current->methods) {
            if (method.first == name) {
                result = Value::from_function(method.second);
                return true;
            }
        }
    }
    return false;
}

Value* ClassObject::find_field(const StringValue& name) {
    for (ClassObject* current = this; current != nullptr; current = current->base) {
        if (Value* field = find_value_field(current->fields, name)) {
            return field;
        }
    }
    return nullptr;
}

Value* ClassObject::find_field(std::string_view name) {
    for (ClassObject* current = this; current != nullptr; current = current->base) {
        if (Value* field = find_value_field(current->fields, name)) {
            return field;
        }
    }
    return nullptr;
}

const Value* ClassObject::find_field(const StringValue& name) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const Value* field = find_value_field(current->fields, name)) {
            return field;
        }
    }
    return nullptr;
}

const Value* ClassObject::find_field(std::string_view name) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const Value* field = find_value_field(current->fields, name)) {
            return field;
        }
    }
    return nullptr;
}

void ClassObject::set_field(const StringValue& name, const Value& value) { set_value_field(fields, name, value); }

Value Value::from_function(ClosureObject* closure) noexcept {
    assert(closure != nullptr);
    const ValueType type = closure->is_c_function() ? ValueType::CFunction : ValueType::Function;
    return from_object(static_cast<Object*>(closure), type);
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
