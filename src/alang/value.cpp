#include "alang/value.h"

#include "alang/gc.h"
#include "alang/vm.h"

namespace alang {

namespace {

const char* const METAMETHOD_NAMES[] = {
    CALL_METAMETHOD_NAME,
    ITER_METAMETHOD_NAME,
    ADD_METAMETHOD_NAME,
    SUBTRACT_METAMETHOD_NAME,
    MULTIPLY_METAMETHOD_NAME,
    DIVIDE_METAMETHOD_NAME,
    INTEGER_DIVIDE_METAMETHOD_NAME,
    MODULO_METAMETHOD_NAME,
    BIT_AND_METAMETHOD_NAME,
    BIT_OR_METAMETHOD_NAME,
    BIT_XOR_METAMETHOD_NAME,
    SHIFT_LEFT_METAMETHOD_NAME,
    SHIFT_RIGHT_METAMETHOD_NAME,
    POSITIVE_METAMETHOD_NAME,
    NEGATIVE_METAMETHOD_NAME,
    BIT_NOT_METAMETHOD_NAME,
    NOT_METAMETHOD_NAME,
    EQUAL_METAMETHOD_NAME,
    LESS_METAMETHOD_NAME,
    LESS_EQUAL_METAMETHOD_NAME,
    GET_METAMETHOD_NAME,
    SET_METAMETHOD_NAME,
};

static_assert(sizeof(METAMETHOD_NAMES) / sizeof(METAMETHOD_NAMES[0]) == static_cast<std::size_t>(MetaMethod::Count));

const Value* find_local_metamethod(const ValueFields& fields, std::uint32_t& missing, MetaMethod method) {
    const std::uint32_t mask = metamethod_mask(method);
    if ((missing & mask) != 0) {
        return nullptr;
    }

    const StringValue name = StringValue::from_short(metamethod_name(method));
    const Value* result = find_value_field(fields, name);
    if (result == nullptr) {
        missing |= mask;
    }
    return result;
}

void invalidate_metamethod_cache(std::uint32_t& missing, const StringValue& name) {
    const std::string_view view = name.view();
    if (view.size() < 4 || view[0] != '_' || view[1] != '_') {
        return;
    }

    MetaMethod method;
    if (metamethod_from_name(view, method)) {
        missing &= ~metamethod_mask(method);
    }
}

} // namespace

const char* metamethod_name(MetaMethod method) noexcept {
    const std::size_t index = static_cast<std::size_t>(method);
    assert(index < static_cast<std::size_t>(MetaMethod::Count));
    return METAMETHOD_NAMES[index];
}

bool metamethod_from_name(std::string_view name, MetaMethod& method) noexcept {
    for (std::size_t index = 0; index < static_cast<std::size_t>(MetaMethod::Count); ++index) {
        if (name == METAMETHOD_NAMES[index]) {
            method = static_cast<MetaMethod>(index);
            return true;
        }
    }
    return false;
}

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

void FieldObject::trace(GarbageCollector& collector) { collector.mark(fields); }

const Value* FieldObject::find_metamethod(MetaMethod method) const {
    return find_local_metamethod(fields, missing_metamethods, method);
}

void FieldObject::set_field(const StringValue& name, const Value& value) {
    invalidate_metamethod_cache(missing_metamethods, name);
    set_value_field(fields, name, value);
}

void ObjectInstance::trace(GarbageCollector& collector) {
    FieldObject::trace(collector);
    collector.mark(class_value);
}

const Value* ObjectInstance::find_metamethod(MetaMethod method) const {
    if (const Value* value = FieldObject::find_metamethod(method)) {
        return value;
    }
    return class_value->find_metamethod(method);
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
        case ValueType::PlainObject:
            return "object";
    }
    return "unknown";
}

void ClassObject::trace(GarbageCollector& collector) {
    FieldObject::trace(collector);
    collector.mark(class_name);
    collector.mark(base);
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

const Value* ClassObject::find_metamethod(MetaMethod method) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const Value* value = current->FieldObject::find_metamethod(method)) {
            return value;
        }
    }
    return nullptr;
}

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
