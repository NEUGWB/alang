#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace alang {

struct VM;
struct CompiledUnit;
struct Thread;
class GarbageCollector;
struct ClosureObject;
struct UpvalueObject;
struct ClassObject;
struct ObjectInstance;

using CFunction = int (*)(VM& vm);

// ============================================================================
// 类型枚举：脚本语言的所有基本类型
// ============================================================================
enum class ValueType : uint8_t {
    Null,        // null
    Bool,        // 布尔
    Int,         // 整数（64 位有符号）
    Float,       // 浮点（64 位 double）
    Function,    // 字节码函数闭包（堆对象指针）
    CFunction,   // C/C++ 宿主函数（共用 ClosureObject）
    ShortString, // 最多 14 字节的内联字符串
    String,      // 字符串（堆对象指针）
    Bytes,       // 字节数组（堆对象指针）
    Class,       // 类实例（可赋值的类值，堆对象指针）
    Object,      // new Class 生成的对象实例（堆对象指针）
};

// ============================================================================
// 堆对象基类：由每个 VM 自己的追踪式 GC 管理
// Function / CFunction / String / Bytes / Class 都继承自它，Value 里只存指针。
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
};

// 字符串对象
struct StringObject : Object {
    std::string data;

    explicit StringObject(std::string s) : data(std::move(s)) {}
};

// 字节数组对象
struct BytesObject : Object {
    std::vector<uint8_t> data;

    BytesObject() = default;
    explicit BytesObject(std::vector<uint8_t> b) : data(std::move(b)) {}
};

// ============================================================================
// Value：15 字节 payload + 1 字节类型
//   - Int/Float/Bool : 通过 memcpy 在 payload 开头读写，避免未对齐访问
//   - Null  : payload 全零
//   - ShortString : payload 内联保存最多 14 字节和结尾 '\0'
//   - Function/CFunction/String/Bytes/Class : payload 开头保存堆对象指针
// ============================================================================
struct Value {
    static constexpr std::size_t PAYLOAD_SIZE = 15;
    static constexpr std::size_t SHORT_STRING_CAPACITY = 14;

    char payload[PAYLOAD_SIZE];
    ValueType type;

private:
    template <typename T> void write_payload(const T& value) noexcept {
        static_assert(sizeof(T) <= PAYLOAD_SIZE, "value does not fit in payload");
        std::memset(payload, 0, sizeof(payload));
        std::memcpy(payload, &value, sizeof(value));
    }

    template <typename T> T read_payload() const noexcept {
        static_assert(sizeof(T) <= PAYLOAD_SIZE, "value does not fit in payload");
        T value{};
        std::memcpy(&value, payload, sizeof(value));
        return value;
    }

public:
    // ---- 构造 ----
    Value() noexcept : payload{}, type(ValueType::Null) {}

    // 整数
    explicit Value(int64_t v) noexcept : payload{}, type(ValueType::Int) { write_payload(v); }
    explicit Value(int32_t v) noexcept : Value(static_cast<int64_t>(v)) {}

    // 浮点
    explicit Value(double v) noexcept : payload{}, type(ValueType::Float) { write_payload(v); }

    // 布尔
    explicit Value(bool v) noexcept : payload{}, type(ValueType::Bool) {
        const std::uint8_t stored = v ? 1 : 0;
        write_payload(stored);
    }

    // Null 便捷构造
    static Value null() noexcept { return Value{}; }

    static Value from_function(ClosureObject* closure) noexcept;

    // 从 GC 堆对象构造；这里只包装指针，不触发分配或收集。
    static Value from_object(Object* obj, ValueType t) noexcept {
        Value v;
        v.type = t;
        v.write_payload(obj);
        return v;
    }

    static Value from_string(StringObject* s) noexcept;

    static Value from_bytes(BytesObject* b) noexcept { return from_object(b, ValueType::Bytes); }

    static Value from_class(ClassObject* class_value) noexcept;
    static Value from_instance(ObjectInstance* instance) noexcept;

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
    bool is_bytes() const noexcept { return type == ValueType::Bytes; }
    bool is_class() const noexcept { return type == ValueType::Class; }
    bool is_instance() const noexcept { return type == ValueType::Object; }

    // 是否是 GC 堆对象类型
    bool is_object() const noexcept {
        return type == ValueType::Function || type == ValueType::CFunction || type == ValueType::String ||
               type == ValueType::Bytes || type == ValueType::Class || type == ValueType::Object;
    }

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
    std::uint64_t as_function() const noexcept;
    CFunction as_c_function() const noexcept;

    StringObject* as_string() const noexcept {
        assert(type == ValueType::String);
        return static_cast<StringObject*>(as_object());
    }

    std::string_view as_string_view() const noexcept;

    BytesObject* as_bytes() const noexcept {
        assert(is_bytes());
        return static_cast<BytesObject*>(as_object());
    }

    ClassObject* as_class() const noexcept;
    ObjectInstance* as_instance() const noexcept;

    Object* as_object() const noexcept {
        assert(is_object());
        return read_payload<Object*>();
    }
};

static_assert(sizeof(Value) == 16, "Value must remain 16 bytes");
static_assert(offsetof(Value, payload) == 0, "Value payload must start at offset 0");
static_assert(offsetof(Value, type) == 15, "Value type must occupy the last byte");

using ValueFields = std::unordered_map<std::string, Value>;

inline Value* find_value_field(ValueFields& fields, const std::string& name) {
    const auto found = fields.find(name);
    return found == fields.end() ? nullptr : &found->second;
}

inline const Value* find_value_field(const ValueFields& fields, const std::string& name) {
    const auto found = fields.find(name);
    return found == fields.end() ? nullptr : &found->second;
}

void set_value_field(ValueFields& fields, const std::string& name, const Value& value);

// Class 是可赋值的运行时值，保存共享的方法表和动态静态字段。
struct ClassObject final : Object {
    std::string class_name;
    bool newable;
    ClassObject* base{nullptr};
    ValueFields fields;
    std::unordered_map<std::string, ClosureObject*> methods;

    explicit ClassObject(std::string name, bool can_use_new = true)
        : class_name(std::move(name)), newable(can_use_new) {}
    void trace(GarbageCollector& collector) override;

    bool set_base(ClassObject* value) noexcept;
    bool inherits_from(const ClassObject* value) const noexcept;
    bool can_use_new() const noexcept;
    void add_method(std::string name, ClosureObject* closure);
    ClosureObject* find_method(const std::string& name) const;
    bool find_class_member(const std::string& name, Value& result) const;
    Value* find_field(const std::string& name);
    const Value* find_field(const std::string& name) const;
    void set_field(const std::string& name, const Value& value);
};

// Object 实例持有 Class；字段可在运行时动态添加，方法由 Class 共享。
struct ObjectInstance : Object {
    ClassObject* class_value;
    ValueFields fields;

    explicit ObjectInstance(ClassObject* source) : class_value(source) { assert(class_value != nullptr); }

    void trace(GarbageCollector& collector) override;

    Value* find_field(const std::string& name) { return find_value_field(fields, name); }

    const Value* find_field(const std::string& name) const { return find_value_field(fields, name); }

    ClosureObject* find_method(const std::string& name) const { return class_value->find_method(name); }

    void set_field(const std::string& name, const Value& value) { set_value_field(fields, name, value); }
};

inline Value Value::from_class(ClassObject* class_value) noexcept {
    return from_object(static_cast<Object*>(class_value), ValueType::Class);
}

inline Value Value::from_instance(ObjectInstance* instance) noexcept {
    return from_object(static_cast<Object*>(instance), ValueType::Object);
}

inline ClassObject* Value::as_class() const noexcept {
    assert(is_class());
    return static_cast<ClassObject*>(as_object());
}

inline ObjectInstance* Value::as_instance() const noexcept {
    assert(is_instance());
    return static_cast<ObjectInstance*>(as_object());
}

// ============================================================================
// 内置成员协议
//
// 每种 ValueType 都可以提供一份 MemberDefinition，包括 Int/Bool 等非对象类型。
// 字段和方法分别存放：字段可返回任意 Value（包括 Function），方法额外接收 receiver。
// ============================================================================
using FieldFunction = Value (*)(VM& vm, const Value& receiver, const char*& out_error);
using MethodFunction = Value (*)(VM& vm, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error);

struct FieldDefinition {
    std::string_view name;
    FieldFunction function;
};

struct MethodDefinition {
    std::string_view name;
    MethodFunction function;
};

struct MemberDefinition {
    const FieldDefinition* fields;
    std::size_t field_count;
    const MethodDefinition* methods;
    std::size_t method_count;
};

Value string_size_member(VM& vm, const Value& receiver, const char*& out_error);

Value string_sub_member(VM& vm, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error);

inline constexpr FieldDefinition STRING_FIELDS[] = {
    {"size", string_size_member},
};

inline constexpr MethodDefinition STRING_METHODS[] = {
    {"sub", string_sub_member},
};

inline constexpr MemberDefinition STRING_MEMBERS = {
    STRING_FIELDS,
    sizeof(STRING_FIELDS) / sizeof(STRING_FIELDS[0]),
    STRING_METHODS,
    sizeof(STRING_METHODS) / sizeof(STRING_METHODS[0]),
};

inline constexpr MemberDefinition EMPTY_MEMBERS = {
    nullptr,
    0,
    nullptr,
    0,
};

const MemberDefinition& member_definition(ValueType type) noexcept;

const FieldDefinition* find_field(const MemberDefinition& definition, std::string_view name) noexcept;

const MethodDefinition* find_method(const MemberDefinition& definition, std::string_view name) noexcept;

// Upvalue 在函数活动时保存所属 thread 和栈的绝对下标；对应调用帧返回时，
// 值被搬到 closed 成员。使用下标而不是 Value*，不会受 Stack::slots 扩容影响。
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
    std::vector<UpvalueObject*> upvalues;

    ClosureObject(CompiledUnit* unit, std::size_t function, std::uint64_t entry, std::size_t arity,
        bool variadic = false)
        : kind(Kind::Bytecode), unit(unit), function(function), entry(entry), arity(arity), variadic(variadic) {
        assert(unit != nullptr);
    }

    // Only useful for detached metadata tests. Executable bytecode closures are
    // always created by VM with a CompiledUnit.
    ClosureObject(std::uint64_t entry, std::size_t arity, bool variadic = false)
        : kind(Kind::Bytecode), unit(nullptr), function(0), entry(entry), arity(arity), variadic(variadic) {}

    ClosureObject(alang::CFunction function, std::size_t arity)
        : kind(Kind::CFunction), unit(nullptr), function(0), c_function(function), arity(arity), variadic(true) {
        assert(c_function != nullptr);
    }

    bool is_bytecode() const noexcept { return kind == Kind::Bytecode; }
    bool is_c_function() const noexcept { return kind == Kind::CFunction; }

    void trace(GarbageCollector& collector) override;

    void add_upvalue(UpvalueObject* upvalue);
};

// ============================================================================
// 类型名字符串（调试用）
// ============================================================================
const char* type_name(ValueType t) noexcept;

} // namespace alang
