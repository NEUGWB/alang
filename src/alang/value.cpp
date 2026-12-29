#include "alang/value.h"

#include "alang/gc.h"
#include "alang/vm.h"

#include <cmath>
#include <functional>

namespace alang {

namespace {

std::size_t combine_hash(std::size_t type, std::size_t payload) noexcept {
    constexpr std::size_t golden_ratio =
        static_cast<std::size_t>(sizeof(std::size_t) == 8 ? 0x9e3779b97f4a7c15ULL : 0x9e3779b9ULL);
    return type ^ (payload + golden_ratio + (type << 6) + (type >> 2));
}

std::size_t key_type_hash(ValueType type) noexcept { return std::hash<std::uint8_t>{}(value_type_bits(type)); }

// Hash the meaningful payload as one normalized 64-bit word. In particular,
// pointers are zero-extended on x86 rather than reading unused payload bytes.
std::uint64_t key_payload(const Value& value) noexcept {
    switch (value.type) {
        case ValueType::Null:
            return 0;
        case ValueType::Bool:
            return value.as_bool() ? 1 : 0;
        case ValueType::Int:
            return static_cast<std::uint64_t>(value.as_int());
        case ValueType::Float: {
            const double number = value.as_float();
            if (std::isnan(number)) {
                return 0x7ff8000000000000ULL;
            }
            const double normalized = number == 0.0 ? 0.0 : number;
            std::uint64_t bits;
            std::memcpy(&bits, &normalized, sizeof(bits));
            return bits;
        }
        case ValueType::Function:
        case ValueType::CFunction:
        case ValueType::Class:
        case ValueType::Object:
        case ValueType::PlainObject:
        case ValueType::GCObject:
            return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(value.as_object()));
        case ValueType::ShortString:
        case ValueType::String:
            break;
    }
    return 0;
}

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
    COMPARE_METAMETHOD_NAME,
    GET_METAMETHOD_NAME,
    SET_METAMETHOD_NAME,
    BOOL_METAMETHOD_NAME,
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

void invalidate_metamethod_cache(std::uint32_t& missing, const Value& key) {
    if (!key.is_string()) {
        return;
    }
    const std::string_view view = key.as_string_view();
    if (view.size() < 4 || view[0] != '_' || view[1] != '_') {
        return;
    }

    MetaMethod method;
    if (metamethod_from_name(view, method)) {
        missing &= ~metamethod_mask(method);
    }
}

} // namespace

std::size_t ValueHash::operator()(const Value& value) const noexcept {
    // Short and heap strings deliberately share one type discriminator so
    // equal text always hashes identically.
    if (value.is_string()) {
        return operator()(value.as_string_view());
    }

    return combine_hash(key_type_hash(value.type), std::hash<std::uint64_t>{}(key_payload(value)));
}

std::size_t ValueHash::operator()(std::string_view value) const noexcept {
    return combine_hash(key_type_hash(ValueType::String), std::hash<std::string_view>{}(value));
}

bool ValueEqual::operator()(const Value& left, const Value& right) const noexcept {
    if (left.is_string() && right.is_string()) {
        return left.as_string_view() == right.as_string_view();
    }
    if (left.type != right.type) {
        return false;
    }

    switch (left.type) {
        case ValueType::Null:
            return true;
        case ValueType::Bool:
            return left.as_bool() == right.as_bool();
        case ValueType::Int:
            return left.as_int() == right.as_int();
        case ValueType::Float:
            return left.as_float() == right.as_float() || (std::isnan(left.as_float()) && std::isnan(right.as_float()));
        case ValueType::Function:
        case ValueType::CFunction:
        case ValueType::Class:
        case ValueType::Object:
        case ValueType::PlainObject:
        case ValueType::GCObject:
            return left.as_object() == right.as_object();
        case ValueType::ShortString:
        case ValueType::String:
            break;
    }
    return false;
}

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

void FieldObject::trace(GarbageCollector& collector) {
    if (weak_keys || weak_values) {
        collector.register_weak_fields(this);
    }
    collector.mark(fields);
}

const char* FieldObject::set_weak_mode(bool keys, bool values) noexcept {
    if (const char* reason = fields.set_weak_mode(keys, values)) {
        return reason;
    }
    weak_keys = keys;
    weak_values = values;
    return nullptr;
}

const Value* FieldObject::find_metamethod(MetaMethod method) const {
    return find_local_metamethod(fields, missing_metamethods, method);
}

bool FieldObject::set_field(const Value& key, const Value& value) {
    if (frozen || weak_field_error(key, value) != nullptr) {
        return false;
    }
    set_field_unchecked(key, value);
    return true;
}

bool FieldObject::set_field(const StringValue& name, const Value& value) { return set_field(name.as_value(), value); }

bool FieldObject::erase_field(const Value& key) {
    if (frozen) {
        return false;
    }
    invalidate_metamethod_cache(missing_metamethods, key);
    return fields.erase(key) != 0;
}

void FieldObject::set_field_unchecked(const Value& key, const Value& value) {
    invalidate_metamethod_cache(missing_metamethods, key);
    set_value_field(fields, key, value);
}

void FieldObject::set_field_unchecked(const StringValue& name, const Value& value) {
    set_field_unchecked(name.as_value(), value);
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
    ValueMapEntry* found = fields.find(name);
    return found == nullptr ? nullptr : &found->second;
}

const Value* find_value_field(const ValueFields& fields, std::string_view name) {
    const ValueMapEntry* found = fields.find(name);
    return found == nullptr ? nullptr : &found->second;
}

void set_value_field(ValueFields& fields, const Value& key, const Value& value) {
    fields.set(key, value);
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
        case ValueType::Class:
            return "class";
        case ValueType::Object:
        case ValueType::PlainObject:
            return "object";
        case ValueType::GCObject:
            return "internal GC object";
    }
    return "unknown";
}

void ClassObject::trace(GarbageCollector& collector) {
    FieldObject::trace(collector);
    collector.mark(class_name);
    collector.mark(base);
    collector.mark(methods);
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

void ClassObject::set_method(const StringValue& name, ClosureObject* closure) {
    assert(closure != nullptr);
    methods.set(name.as_value(), Value::from_function(closure));
}

ClosureObject* ClassObject::find_method(const StringValue& name) const {
    return find_method(name, ValueHash{}(name.as_value()));
}

ClosureObject* ClassObject::find_method(const StringValue& name, std::size_t hash) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        const ValueMapEntry* found = current->methods.find(name.as_value(), hash);
        if (found != nullptr) {
            return found->second.as_closure();
        }
    }
    return nullptr;
}

ClosureObject* ClassObject::find_method(std::string_view name) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const ValueMapEntry* found = current->methods.find(name)) {
            return found->second.as_closure();
        }
    }
    return nullptr;
}

bool ClassObject::find_class_member(const StringValue& name, Value& result) const {
    return find_class_member(name, ValueHash{}(name.as_value()), result);
}

bool ClassObject::find_class_member(const StringValue& name, std::size_t hash, Value& result) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const Value* field = find_value_field(current->fields, name.as_value(), hash)) {
            result = *field;
            return true;
        }
        const ValueMapEntry* method = current->methods.find(name.as_value(), hash);
        if (method != nullptr) {
            result = method->second;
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
        if (const ValueMapEntry* method = current->methods.find(name)) {
            result = method->second;
            return true;
        }
    }
    return false;
}

Value* ClassObject::find_field(const Value& key) {
    for (ClassObject* current = this; current != nullptr; current = current->base) {
        if (Value* field = current->FieldObject::find_field(key)) {
            return field;
        }
    }
    return nullptr;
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

const Value* ClassObject::find_field(const Value& key) const {
    return find_field(key, ValueHash{}(key));
}

const Value* ClassObject::find_field(const Value& key, std::size_t hash) const {
    for (const ClassObject* current = this; current != nullptr; current = current->base) {
        if (const Value* field = current->FieldObject::find_field(key, hash)) {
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

std::uint64_t Value::function_entry() const noexcept {
    assert(is_bytecode_function());
    return as_closure()->entry;
}

CFunction Value::as_c_function() const noexcept {
    assert(is_c_function());
    return as_closure()->c_function;
}
} // namespace alang
