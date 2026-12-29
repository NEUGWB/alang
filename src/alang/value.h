#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <string_view>
#include <utility>

namespace alang {

struct VM;
struct CompiledUnit;
struct Thread;
struct GCLinkedObject;
class GarbageCollector;
struct ClosureObject;
struct UpvalueObject;
struct FieldObject;
struct ClassObject;
struct ObjectInstance;
struct PlainObject;
class StringValue;
template <typename T, int MinimumCapacity> class SlotBuffer;
template <typename T> struct SlotBufferObject;

using CFunction = int (*)(VM& vm);

// ============================================================================
// 类型枚举：脚本语言的所有基本类型
// ============================================================================
// Bits 6/7 classify numbers, bit 5 marks GC pointers, and bits 0..4 identify
// the remaining types. Null stays zero for stack initialization via memset.
inline constexpr uint8_t VALUE_TYPE_GC_BIT = 1u << 5;
inline constexpr uint8_t VALUE_TYPE_NUMBER_BIT = 1u << 6;
inline constexpr uint8_t VALUE_TYPE_FLOAT_BIT = 1u << 7;

enum class ValueType : uint8_t {
    Null = 0,                                             // null
    Bool = 1,                                             // 布尔
    Function = VALUE_TYPE_GC_BIT | 2,                     // 字节码函数闭包（堆对象指针）
    CFunction = VALUE_TYPE_GC_BIT | 3,                    // C/C++ 宿主函数（共用 ClosureObject）
    ShortString = 4,                                      // 最多 14 字节的内联字符串
    String = VALUE_TYPE_GC_BIT | 5,                       // 字符串（堆对象指针）
    Class = VALUE_TYPE_GC_BIT | 6,                        // 类实例（可赋值的类值，堆对象指针）
    Object = VALUE_TYPE_GC_BIT | 7,                       // new Class 生成的对象实例（堆对象指针）
    PlainObject = VALUE_TYPE_GC_BIT | 8,                  // 不属于任何 Class 的纯字段对象（堆对象指针）
    GCObject = VALUE_TYPE_GC_BIT | 9,                     // 仅运行时内部使用的通用 GC 对象
    Int = VALUE_TYPE_NUMBER_BIT,                          // 整数（64 位有符号）
    Float = VALUE_TYPE_NUMBER_BIT | VALUE_TYPE_FLOAT_BIT, // 浮点（64 位 double）
};

constexpr uint8_t value_type_bits(ValueType type) noexcept { return static_cast<uint8_t>(type); }

constexpr bool is_number_type(ValueType type) noexcept { return (value_type_bits(type) & VALUE_TYPE_NUMBER_BIT) != 0; }

constexpr bool both_number_types(ValueType left, ValueType right) noexcept {
    return (value_type_bits(left) & value_type_bits(right) & VALUE_TYPE_NUMBER_BIT) != 0;
}

static_assert(is_number_type(ValueType::Int));
static_assert(is_number_type(ValueType::Float));
static_assert((value_type_bits(ValueType::Int) & VALUE_TYPE_FLOAT_BIT) == 0);
static_assert((value_type_bits(ValueType::Float) & VALUE_TYPE_FLOAT_BIT) != 0);
static_assert(((value_type_bits(ValueType::Null) | value_type_bits(ValueType::Bool) |
                   value_type_bits(ValueType::Function) | value_type_bits(ValueType::CFunction) |
                   value_type_bits(ValueType::ShortString) | value_type_bits(ValueType::String) |
                   value_type_bits(ValueType::Class) | value_type_bits(ValueType::Object) |
                   value_type_bits(ValueType::PlainObject) | value_type_bits(ValueType::GCObject)) &
                  (VALUE_TYPE_NUMBER_BIT | VALUE_TYPE_FLOAT_BIT)) == 0);
static_assert(((value_type_bits(ValueType::Function) & value_type_bits(ValueType::CFunction) &
                   value_type_bits(ValueType::String) & value_type_bits(ValueType::Class) &
                   value_type_bits(ValueType::Object) & value_type_bits(ValueType::PlainObject) &
                   value_type_bits(ValueType::GCObject)) &
                  VALUE_TYPE_GC_BIT) != 0);
static_assert(((value_type_bits(ValueType::Null) | value_type_bits(ValueType::Bool) |
                   value_type_bits(ValueType::ShortString) | value_type_bits(ValueType::Int) |
                   value_type_bits(ValueType::Float)) &
                  VALUE_TYPE_GC_BIT) == 0);
static_assert(value_type_bits(ValueType::Null) == 0);

// ============================================================================
// 堆对象基类：由每个 VM 自己的追踪式 GC 管理
// Function / CFunction / String / Class 都继承自它，Value 里只存指针。
// ============================================================================
struct Object {
    // GC 内部使用的对象大小和标记位。
    std::size_t gc_size{0};
    bool gc_marked{false};

    Object() = default;
    virtual ~Object() = default;

    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;

    virtual void trace(GarbageCollector&) {}
    virtual void bind_gc(GarbageCollector&) {}
    virtual GCLinkedObject* as_linked_object() noexcept { return nullptr; }
};

// Intrusive GC list node for objects that can be released before a collection.
// Other objects keep their compact Object header and remain in the pointer array.
struct GCLinkedObject : Object {
    GCLinkedObject* gc_previous{nullptr};
    GCLinkedObject* gc_next{nullptr};
    // Explicit roots (temporary guards or live CallResults) keep linked
    // objects alive and prevent release_linked from freeing them early.
    std::size_t root_count{0};

    GCLinkedObject* as_linked_object() noexcept override { return this; }
};

// Long strings are immutable, so their bytes live in the same allocation as
// the GC header. data[1] is an intentional trailing-array layout: the
// allocator reserves length additional bytes for the contents and final '\0'.
struct StringObject final : Object {
    std::size_t length;
    char data[1];

    explicit StringObject(std::string_view value) : length(value.size()), data{} {
        if (!value.empty()) {
            std::memcpy(data, value.data(), value.size());
        }
        data[length] = '\0';
    }

    std::string_view view() const noexcept { return {data, length}; }
};

// ============================================================================
// Value：15 字节 payload + 1 字节类型
//   - Int/Float/Bool : 通过 memcpy 在 payload 开头读写，避免未对齐访问
//   - Null  : payload 全零
//   - ShortString : payload 内联保存最多 14 字节和结尾 '\0'
//   - Function/CFunction/String/Class : payload 开头保存堆对象指针
// ============================================================================
struct Value {
    static constexpr std::size_t PAYLOAD_SIZE = 15;
    static constexpr std::size_t SHORT_STRING_CAPACITY = 14;

    char payload[PAYLOAD_SIZE];
    ValueType type;

private:
    friend class Stack;
    template <typename T, int MinimumCapacity> friend class SlotBuffer;
    template <typename T> friend struct SlotBufferObject;

    // Stack allocates uninitialized Value arrays and only exposes slots below
    // its logical top. Keeping this constructor private prevents other code
    // from accidentally observing an uninitialized Value.
    Value() noexcept = default;

    struct NullTag {};

    explicit Value(NullTag) noexcept : payload{}, type(ValueType::Null) {}

    template <typename T> void write_payload(const T& value) noexcept {
        static_assert(sizeof(T) <= PAYLOAD_SIZE, "value does not fit in payload");
        std::memcpy(payload, &value, sizeof(value));
    }

    template <typename T> T read_payload() const noexcept {
        static_assert(sizeof(T) <= PAYLOAD_SIZE, "value does not fit in payload");
        T value;
        std::memcpy(&value, payload, sizeof(value));
        return value;
    }

public:
    // ---- 构造 ----
    // 整数
    explicit Value(int64_t v) noexcept : type(ValueType::Int) { write_payload(v); }
    explicit Value(int32_t v) noexcept : Value(static_cast<int64_t>(v)) {}

    // 浮点
    explicit Value(double v) noexcept : type(ValueType::Float) { write_payload(v); }

    // 布尔
    explicit Value(bool v) noexcept : type(ValueType::Bool) {
        const std::uint8_t stored = v ? 1 : 0;
        write_payload(stored);
    }

    // Null 便捷构造
    static Value null() noexcept { return Value(NullTag{}); }

    static Value from_function(ClosureObject* closure) noexcept;

    // 从 GC 堆对象构造；这里只包装指针，不触发分配或收集。
    static Value from_object(Object* obj, ValueType t) noexcept {
        Value v = null();
        v.type = t;
        v.write_payload(obj);
        return v;
    }

    static Value from_gc_object(Object* obj) noexcept {
        assert(obj != nullptr);
        return from_object(obj, ValueType::GCObject);
    }

    static Value from_string(StringObject* s) noexcept;

    static Value from_class(ClassObject* class_value) noexcept;
    static Value from_instance(ObjectInstance* instance) noexcept;
    static Value from_plain_object(PlainObject* object) noexcept;

    // ---- 类型判断 ----
    bool is_null() const noexcept { return type == ValueType::Null; }
    bool is_bool() const noexcept { return type == ValueType::Bool; }
    bool is_int() const noexcept { return type == ValueType::Int; }
    bool is_float() const noexcept { return type == ValueType::Float; }
    bool is_bytecode_function() const noexcept { return type == ValueType::Function; }
    bool is_c_function() const noexcept { return type == ValueType::CFunction; }
    bool is_function() const noexcept { return is_bytecode_function() || is_c_function(); }
    bool is_short_string() const noexcept { return type == ValueType::ShortString; }
    bool is_string() const noexcept { return is_short_string() || type == ValueType::String; }
    bool is_class() const noexcept { return type == ValueType::Class; }
    bool is_instance() const noexcept { return type == ValueType::Object; }
    bool is_plain_object() const noexcept { return type == ValueType::PlainObject; }
    bool is_dynamic_object() const noexcept { return is_instance() || is_plain_object(); }
    bool is_field_object() const noexcept { return is_class() || is_dynamic_object(); }

    // 是否是 GC 堆对象类型
    bool is_gc_object() const noexcept { return (value_type_bits(type) & VALUE_TYPE_GC_BIT) != 0; }

    // ---- 值访问 ----
    int64_t as_int() const noexcept {
        assert(is_int());
        return read_payload<int64_t>();
    }

    double as_float() const noexcept {
        assert(is_float());
        return read_payload<double>();
    }

    bool as_bool() const noexcept {
        assert(is_bool());
        return read_payload<std::uint8_t>() != 0;
    }

    ClosureObject* as_closure() const noexcept;
    std::uint64_t function_entry() const noexcept;
    CFunction as_c_function() const noexcept;

    StringObject* as_string() const noexcept {
        assert(type == ValueType::String);
        return static_cast<StringObject*>(as_object());
    }

    std::string_view as_string_view() const noexcept;

    ClassObject* as_class() const noexcept;
    ObjectInstance* as_instance() const noexcept;
    PlainObject* as_plain_object() const noexcept;
    FieldObject* as_dynamic_object() const noexcept;
    FieldObject* as_field_object() const noexcept;

    Object* as_object() const noexcept {
        assert(is_gc_object());
        return read_payload<Object*>();
    }
};

static_assert(sizeof(Value) == 16, "Value must remain 16 bytes");
static_assert(offsetof(Value, payload) == 0, "Value payload must start at offset 0");
static_assert(offsetof(Value, type) == 15, "Value type must occupy the last byte");

// A type-safe script string. Short strings remain inline in the contained
// Value; longer strings point to a GC-managed StringObject. Any Object that
// stores a StringValue must mark it from trace().
class StringValue {
public:
    StringValue() noexcept : value(Value::null()) {
        value.type = ValueType::ShortString;
        std::memset(value.payload, 0, sizeof(value.payload));
    }

    template <std::size_t Size> StringValue(const char (&source)[Size]) noexcept : StringValue() {
        static_assert(Size > 0, "string literal includes a null terminator");
        static_assert(Size - 1 <= Value::SHORT_STRING_CAPACITY, "long strings must be allocated by VM");
        if constexpr (Size > 1) {
            std::memcpy(value.payload, source, Size - 1);
        }
    }

    static StringValue from_value(const Value& source) noexcept {
        assert(source.is_string());
        return StringValue(source);
    }

    static StringValue from_short(std::string_view source) noexcept {
        assert(source.size() <= Value::SHORT_STRING_CAPACITY);
        assert(source.find('\0') == std::string_view::npos);
        Value result = Value::null();
        result.type = ValueType::ShortString;
        std::memset(result.payload, 0, sizeof(result.payload));
        if (!source.empty()) {
            std::memcpy(result.payload, source.data(), source.size());
        }
        return StringValue(result);
    }

    const Value& as_value() const noexcept { return value; }
    std::string_view view() const noexcept { return value.as_string_view(); }
    const char* c_str() const noexcept { return value.is_short_string() ? value.payload : value.as_string()->data; }
    bool empty() const noexcept { return view().empty(); }
    std::size_t size() const noexcept { return view().size(); }
    std::size_t find(std::string_view text) const noexcept { return view().find(text); }

    friend bool operator==(const StringValue& left, const StringValue& right) noexcept {
        return left.view() == right.view();
    }
    friend bool operator!=(const StringValue& left, const StringValue& right) noexcept { return !(left == right); }
    friend bool operator==(const StringValue& left, std::string_view right) noexcept { return left.view() == right; }
    friend bool operator==(std::string_view left, const StringValue& right) noexcept { return left == right.view(); }
    template <std::size_t Size> friend bool operator==(const StringValue& left, const char (&right)[Size]) noexcept {
        return left.view() == std::string_view(right, Size - 1);
    }
    template <std::size_t Size> friend bool operator==(const char (&left)[Size], const StringValue& right) noexcept {
        return std::string_view(left, Size - 1) == right.view();
    }

private:
    explicit StringValue(const Value& source) noexcept : value(source) {}

    Value value;
};

// Field keys use value identity without invoking script metamethods. Primitive
// values are compared by type and value, strings by contents, and GC objects
// by their tagged pointer identity.
struct ValueHash {
    std::size_t operator()(const Value& value) const noexcept;
    std::size_t operator()(std::string_view value) const noexcept;
};

struct ValueEqual {
    bool operator()(const Value& left, const Value& right) const noexcept;
};

// Open-addressed runtime table. Bucket storage is a GC-managed linked buffer;
// the containing VM or FieldObject traces that buffer.
struct ValueMapEntry {
    Value first{Value::null()};
    Value second{Value::null()};
    std::uint8_t state{0}; // 0 empty, 1 occupied, 2 deleted
};

class ValueMap {
public:
    class Iterator {
    public:
        using value_type = ValueMapEntry;
        using reference = const ValueMapEntry&;
        using pointer = const ValueMapEntry*;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::forward_iterator_tag;

        Iterator(const ValueMapEntry* current, const ValueMapEntry* end) noexcept : current(current), last(end) {
            skip();
        }
        reference operator*() const noexcept { return *current; }
        pointer operator->() const noexcept { return current; }
        Iterator& operator++() noexcept {
            ++current;
            skip();
            return *this;
        }
        bool operator==(const Iterator& other) const noexcept { return current == other.current; }
        bool operator!=(const Iterator& other) const noexcept { return !(*this == other); }

    private:
        void skip() noexcept {
            while (current != last && current->state != 1) {
                ++current;
            }
        }
        const ValueMapEntry* current;
        const ValueMapEntry* last;
    };

    ValueMap() noexcept = default;
    explicit ValueMap(GarbageCollector& collector) noexcept : collector(&collector) {}
    ValueMap(const ValueMap&) = delete;
    ValueMap& operator=(const ValueMap&) = delete;

    void bind(GarbageCollector& source, Object* source_owner) noexcept {
        collector = &source;
        owner = source_owner;
    }
    std::size_t size() const noexcept { return count; }
    bool empty() const noexcept { return count == 0; }
    ValueMapEntry* find(const Value& key) noexcept;
    const ValueMapEntry* find(const Value& key) const noexcept;
    // The supplied hash must be ValueHash{}(key), computed in this process.
    ValueMapEntry* find(const Value& key, std::size_t hash) noexcept;
    const ValueMapEntry* find(const Value& key, std::size_t hash) const noexcept;
    ValueMapEntry* find(std::string_view key) noexcept;
    const ValueMapEntry* find(std::string_view key) const noexcept;
    void set(const Value& key, const Value& value);
    std::size_t erase(const Value& key) noexcept;
    const char* weak_field_error(const Value& key, const Value& value) const noexcept;
    // Returns an error without changing the mode if existing entries are invalid.
    const char* set_weak_mode(bool keys, bool values) noexcept;
    Iterator begin() const noexcept;
    Iterator end() const noexcept;
    void trace(GarbageCollector& destination) const;
    SlotBufferObject<ValueMapEntry>* storage() const noexcept { return buckets; }

private:
    void rehash(std::size_t capacity);
    std::size_t find_slot(const Value& key, std::size_t hash) const noexcept;
    ValueMapEntry* data() const noexcept;
    std::size_t capacity() const noexcept;

    GarbageCollector* collector{nullptr};
    Object* owner{nullptr};
    SlotBufferObject<ValueMapEntry>* buckets{nullptr};
    std::size_t count{0};
    std::size_t used{0};
    bool weak_keys{false};
    bool weak_values{false};
};

using ValueFields = ValueMap;

enum class MetaMethod : std::uint8_t {
    Call,
    Iter,
    Add,
    Subtract,
    Multiply,
    Divide,
    IntegerDivide,
    Modulo,
    BitAnd,
    BitOr,
    BitXor,
    ShiftLeft,
    ShiftRight,
    Positive,
    Negative,
    BitNot,
    Not,
    Equal,
    Compare,
    Get,
    Set,
    Bool,
    Count,
};

inline constexpr char CALL_METAMETHOD_NAME[] = "__call";
inline constexpr char ITER_METAMETHOD_NAME[] = "__iter";
inline constexpr char ADD_METAMETHOD_NAME[] = "__add";
inline constexpr char SUBTRACT_METAMETHOD_NAME[] = "__sub";
inline constexpr char MULTIPLY_METAMETHOD_NAME[] = "__mul";
inline constexpr char DIVIDE_METAMETHOD_NAME[] = "__div";
inline constexpr char INTEGER_DIVIDE_METAMETHOD_NAME[] = "__idiv";
inline constexpr char MODULO_METAMETHOD_NAME[] = "__mod";
inline constexpr char BIT_AND_METAMETHOD_NAME[] = "__band";
inline constexpr char BIT_OR_METAMETHOD_NAME[] = "__bor";
inline constexpr char BIT_XOR_METAMETHOD_NAME[] = "__bxor";
inline constexpr char SHIFT_LEFT_METAMETHOD_NAME[] = "__shl";
inline constexpr char SHIFT_RIGHT_METAMETHOD_NAME[] = "__shr";
inline constexpr char POSITIVE_METAMETHOD_NAME[] = "__pos";
inline constexpr char NEGATIVE_METAMETHOD_NAME[] = "__neg";
inline constexpr char BIT_NOT_METAMETHOD_NAME[] = "__bnot";
inline constexpr char NOT_METAMETHOD_NAME[] = "__not";
inline constexpr char EQUAL_METAMETHOD_NAME[] = "__eq";
inline constexpr char COMPARE_METAMETHOD_NAME[] = "__cmp";
inline constexpr char GET_METAMETHOD_NAME[] = "__get";
inline constexpr char SET_METAMETHOD_NAME[] = "__set";
inline constexpr char BOOL_METAMETHOD_NAME[] = "__bool";

const char* metamethod_name(MetaMethod method) noexcept;
bool metamethod_from_name(std::string_view name, MetaMethod& method) noexcept;

constexpr std::uint32_t metamethod_mask(MetaMethod method) noexcept {
    return std::uint32_t{1} << static_cast<std::uint8_t>(method);
}

static_assert(static_cast<std::uint8_t>(MetaMethod::Count) <= 32, "metamethod absence cache must fit in 32 bits");

inline Value* find_value_field(ValueFields& fields, const Value& key) {
    ValueMapEntry* found = fields.find(key);
    return found == nullptr ? nullptr : &found->second;
}

inline const Value* find_value_field(const ValueFields& fields, const Value& key) {
    const ValueMapEntry* found = fields.find(key);
    return found == nullptr ? nullptr : &found->second;
}

inline const Value* find_value_field(const ValueFields& fields, const Value& key, std::size_t hash) {
    const ValueMapEntry* found = fields.find(key, hash);
    return found == nullptr ? nullptr : &found->second;
}

inline Value* find_value_field(ValueFields& fields, const StringValue& name) {
    return find_value_field(fields, name.as_value());
}

inline const Value* find_value_field(const ValueFields& fields, const StringValue& name) {
    return find_value_field(fields, name.as_value());
}

Value* find_value_field(ValueFields& fields, std::string_view name);
const Value* find_value_field(const ValueFields& fields, std::string_view name);
void set_value_field(ValueFields& fields, const Value& key, const Value& value);
inline void set_value_field(ValueFields& fields, const StringValue& name, const Value& value) {
    set_value_field(fields, name.as_value(), value);
}

// Shared storage and own-field behavior for Class values, Class instances,
// and classless plain objects. Derived types keep their distinct lookup rules.
struct FieldObject : Object {
    mutable std::uint32_t missing_metamethods{0};
    bool frozen{false};

private:
    bool weak_keys{false};
    bool weak_values{false};

public:
    ValueFields fields;

    void bind_gc(GarbageCollector& collector) override { fields.bind(collector, this); }
    void trace(GarbageCollector& collector) override;

    Value* find_field(const Value& key) { return find_value_field(fields, key); }
    Value* find_field(const StringValue& name) { return find_value_field(fields, name); }
    Value* find_field(std::string_view name) { return find_value_field(fields, name); }
    template <std::size_t Size> Value* find_field(const char (&name)[Size]) {
        return find_field(std::string_view(name, Size - 1));
    }

    const Value* find_field(const Value& key) const { return find_value_field(fields, key); }
    const Value* find_field(const Value& key, std::size_t hash) const { return find_value_field(fields, key, hash); }
    const Value* find_field(const StringValue& name) const { return find_value_field(fields, name); }
    const Value* find_field(std::string_view name) const { return find_value_field(fields, name); }
    template <std::size_t Size> const Value* find_field(const char (&name)[Size]) const {
        return find_field(std::string_view(name, Size - 1));
    }

    const Value* find_metamethod(MetaMethod method) const;
    bool set_field(const Value& key, const Value& value);
    bool set_field(const StringValue& name, const Value& value);
    // Own fields only. False means absent or frozen; null remains a present field.
    bool erase_field(const Value& key);
    bool has_weak_keys() const noexcept { return weak_keys; }
    bool has_weak_values() const noexcept { return weak_values; }
    const char* weak_field_error(const Value& key, const Value& value) const noexcept {
        return fields.weak_field_error(key, value);
    }
    // Change the mode through this setter so the bucket tracer stays in sync.
    const char* set_weak_mode(bool keys, bool values) noexcept;
    void set_field_unchecked(const Value& key, const Value& value);
    void set_field_unchecked(const StringValue& name, const Value& value);
};

// Class 是可赋值的运行时值，分别保存动态静态字段和实例 method。
struct ClassObject : FieldObject {
    StringValue class_name;
    bool newable;
    ClassObject* base{nullptr};
    ValueMap methods;

    explicit ClassObject(StringValue name, bool can_use_new = true) : class_name(name), newable(can_use_new) {}
    void bind_gc(GarbageCollector& collector) override {
        FieldObject::bind_gc(collector);
        methods.bind(collector, this);
    }
    void trace(GarbageCollector& collector) override;

    bool set_base(ClassObject* value) noexcept;
    bool inherits_from(const ClassObject* value) const noexcept;
    bool can_use_new() const noexcept;
    void set_method(const StringValue& name, ClosureObject* closure);
    ClosureObject* find_method(const StringValue& name) const;
    ClosureObject* find_method(const StringValue& name, std::size_t hash) const;
    ClosureObject* find_method(std::string_view name) const;
    template <std::size_t Size> ClosureObject* find_method(const char (&name)[Size]) const {
        return find_method(std::string_view(name, Size - 1));
    }
    bool find_class_member(const StringValue& name, Value& result) const;
    bool find_class_member(const StringValue& name, std::size_t hash, Value& result) const;
    bool find_class_member(std::string_view name, Value& result) const;
    template <std::size_t Size> bool find_class_member(const char (&name)[Size], Value& result) const {
        return find_class_member(std::string_view(name, Size - 1), result);
    }
    Value* find_field(const Value& key);
    Value* find_field(const StringValue& name);
    Value* find_field(std::string_view name);
    template <std::size_t Size> Value* find_field(const char (&name)[Size]) {
        return find_field(std::string_view(name, Size - 1));
    }
    const Value* find_field(const Value& key) const;
    const Value* find_field(const Value& key, std::size_t hash) const;
    const Value* find_field(const StringValue& name) const;
    const Value* find_field(std::string_view name) const;
    template <std::size_t Size> const Value* find_field(const char (&name)[Size]) const {
        return find_field(std::string_view(name, Size - 1));
    }
    const Value* find_metamethod(MetaMethod method) const;
};

// Object 实例持有 Class；字段可在运行时动态添加，方法由 Class 共享。
struct ObjectInstance : FieldObject {
    ClassObject* class_value;

    explicit ObjectInstance(ClassObject* source) : class_value(source) { assert(class_value != nullptr); }

    void trace(GarbageCollector& collector) override;

    ClosureObject* find_method(const StringValue& name) const { return class_value->find_method(name); }
    ClosureObject* find_method(const StringValue& name, std::size_t hash) const {
        return class_value->find_method(name, hash);
    }
    ClosureObject* find_method(std::string_view name) const { return class_value->find_method(name); }
    template <std::size_t Size> ClosureObject* find_method(const char (&name)[Size]) const {
        return find_method(std::string_view(name, Size - 1));
    }

    const Value* find_metamethod(MetaMethod method) const;
};

// A script-created dynamic record. It has fields and own metamethods, but no
// Class, inheritance chain, or receiver-injecting methods table.
struct PlainObject final : FieldObject {};

inline Value Value::from_class(ClassObject* class_value) noexcept {
    return from_object(static_cast<Object*>(class_value), ValueType::Class);
}

inline Value Value::from_instance(ObjectInstance* instance) noexcept {
    return from_object(static_cast<Object*>(instance), ValueType::Object);
}

inline Value Value::from_plain_object(PlainObject* object) noexcept {
    return from_object(static_cast<Object*>(object), ValueType::PlainObject);
}

inline ClassObject* Value::as_class() const noexcept {
    assert(is_class());
    return static_cast<ClassObject*>(as_object());
}

inline ObjectInstance* Value::as_instance() const noexcept {
    assert(is_instance());
    return static_cast<ObjectInstance*>(as_object());
}

inline PlainObject* Value::as_plain_object() const noexcept {
    assert(is_plain_object());
    return static_cast<PlainObject*>(as_object());
}

inline FieldObject* Value::as_dynamic_object() const noexcept {
    assert(is_dynamic_object());
    return is_instance() ? static_cast<FieldObject*>(as_instance()) : static_cast<FieldObject*>(as_plain_object());
}

inline FieldObject* Value::as_field_object() const noexcept {
    assert(is_field_object());
    return is_class() ? static_cast<FieldObject*>(as_class()) : as_dynamic_object();
}

// Upvalue 在函数活动时保存所属 thread 和栈的绝对下标；对应调用帧返回时，
// 值被搬到 closed 成员。使用下标而不是 Value*，不会受 Stack 重新分配影响。
struct UpvalueObject final : Object {
    enum class State : std::uint8_t { Open, Closed };

    struct OpenValue {
        Thread* thread;
        std::size_t stack_index;
    };

    State state{State::Open};
    union {
        OpenValue open;
        Value closed;
    };

    UpvalueObject(Thread* thread, std::size_t index) noexcept : state(State::Open), open{thread, index} {
        assert(thread != nullptr);
    }

    explicit UpvalueObject(const Value& value) noexcept : state(State::Closed), closed(value) {}

    ~UpvalueObject() override;

    void trace(GarbageCollector& collector) override;

    bool is_open() const noexcept { return state == State::Open; }

    void close(const Value& value);

    void set_closed(const Value& value);
};

struct ClosureObject final : Object {
    enum class Kind : std::uint8_t {
        Bytecode,
        CFunction,
    };

    Kind kind;
    CompiledUnit* unit;
    std::size_t function;
    union {
        std::uint64_t entry;
        alang::CFunction c_function;
    };
    std::size_t arity;
    bool variadic;
    std::size_t upvalue_count;
    UpvalueObject* upvalues[1];

    ClosureObject(CompiledUnit* unit, std::size_t function, std::uint64_t entry, std::size_t arity, bool variadic,
        std::size_t upvalue_count)
        : kind(Kind::Bytecode), unit(unit), function(function), entry(entry), arity(arity), variadic(variadic),
          upvalue_count(upvalue_count), upvalues{} {
        assert(unit != nullptr);
        for (std::size_t i = 0; i < upvalue_count; ++i) {
            upvalues[i] = nullptr;
        }
    }

    ClosureObject(alang::CFunction function, std::size_t arity, std::size_t upvalue_count = 0)
        : kind(Kind::CFunction), unit(nullptr), function(0), c_function(function), arity(arity), variadic(true),
          upvalue_count(upvalue_count), upvalues{} {
        assert(c_function != nullptr);
        for (std::size_t i = 0; i < upvalue_count; ++i) {
            upvalues[i] = nullptr;
        }
    }

    static std::size_t extra_size(std::size_t count) {
        if (count <= 1) {
            return 0;
        }
        if (count - 1 > std::numeric_limits<std::size_t>::max() / sizeof(UpvalueObject*)) {
            throw std::bad_array_new_length();
        }
        return (count - 1) * sizeof(UpvalueObject*);
    }

    bool is_bytecode() const noexcept { return kind == Kind::Bytecode; }
    bool is_c_function() const noexcept { return kind == Kind::CFunction; }

    void trace(GarbageCollector& collector) override;

    void set_upvalue(std::size_t index, UpvalueObject* upvalue) noexcept {
        assert(index < upvalue_count);
        upvalues[index] = upvalue;
    }
};

// ============================================================================
// 类型名字符串（调试用）
// ============================================================================
const char* type_name(ValueType t) noexcept;

} // namespace alang
