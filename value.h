#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <new>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <cassert>

namespace alang {

struct VM;
struct ClosureObject;
struct UpvalueObject;
struct ClassObject;
struct ObjectInstance;

using CFunction = int (*)(VM& vm);

// ============================================================================
// 类型枚举：脚本语言的所有基本类型
// ============================================================================
enum class ValueType : uint8_t {
    Null,   // null
    Bool,   // 布尔
    Int,    // 整数（64 位有符号）
    Float,  // 浮点（64 位 double）
    Function, // 字节码函数闭包（堆对象指针）
    CFunction, // C/C++ 宿主函数（共用 ClosureObject）
    ShortString, // 最多 14 字节的内联字符串
    String, // 字符串（堆对象指针）
    Bytes,  // 字节数组（堆对象指针）
    Class,  // 类实例（可赋值的类值，堆对象指针）
    Object, // new Class 生成的对象实例（堆对象指针）
};

// ============================================================================
// 堆对象基类：带引用计数
// Function / CFunction / String / Bytes / Class 都继承自它，Value 里只存指针。
// ============================================================================
struct Object {
    // 单线程运行，引用计数用普通整型即可，无需原子操作
    int32_t refcount{1};

    Object() = default;
    virtual ~Object() = default;

    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;

    void retain() noexcept { ++refcount; }

    // 返回 true 表示对象已被销毁
    bool release() noexcept {
        if (--refcount == 0) {
            delete this;
            return true;
        }
        return false;
    }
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
    template <typename T>
    void write_payload(const T& value) noexcept {
        static_assert(sizeof(T) <= PAYLOAD_SIZE, "value does not fit in payload");
        std::memset(payload, 0, sizeof(payload));
        std::memcpy(payload, &value, sizeof(value));
    }

    template <typename T>
    T read_payload() const noexcept {
        static_assert(sizeof(T) <= PAYLOAD_SIZE, "value does not fit in payload");
        T value{};
        std::memcpy(&value, payload, sizeof(value));
        return value;
    }

public:

    // ---- 构造 ----
    Value() noexcept : payload{}, type(ValueType::Null) {}

    // 整数
    explicit Value(int64_t v) noexcept
        : payload{}, type(ValueType::Int) {
        write_payload(v);
    }
    explicit Value(int32_t v) noexcept
        : Value(static_cast<int64_t>(v)) {}

    // 浮点
    explicit Value(double v) noexcept : payload{}, type(ValueType::Float) {
        write_payload(v);
    }

    // 布尔
    explicit Value(bool v) noexcept : payload{}, type(ValueType::Bool) {
        const std::uint8_t stored = v ? 1 : 0;
        write_payload(stored);
    }

    // Null 便捷构造
    static Value null() noexcept { return Value{}; }

    static Value from_function(ClosureObject* closure) noexcept;
    static Value from_function(std::uint64_t entry, std::size_t arity = 0);
    static Value from_c_function(CFunction function, std::size_t arity = 0);

    // 从堆对象构造（不增加引用计数，直接接管指针）
    static Value from_object(Object* obj, ValueType t) noexcept {
        Value v;
        v.type = t;
        v.write_payload(obj);
        return v;
    }

    static Value from_string(StringObject* s) noexcept {
        return from_object(s, ValueType::String);
    }

    static Value from_string(std::string_view string) {
        // '\0' 是短字符串的长度终止符；包含内嵌零字节时仍使用堆字符串。
        if (string.size() <= SHORT_STRING_CAPACITY &&
            string.find('\0') == std::string_view::npos) {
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

    static Value from_bytes(BytesObject* b) noexcept {
        return from_object(b, ValueType::Bytes);
    }

    static Value from_class(ClassObject* class_value) noexcept;
    static Value from_instance(ObjectInstance* instance) noexcept;

    // ---- 类型判断 ----
    bool is_null()   const noexcept { return type == ValueType::Null; }
    bool is_bool()   const noexcept { return type == ValueType::Bool; }
    bool is_int()    const noexcept { return type == ValueType::Int; }
    bool is_float()  const noexcept { return type == ValueType::Float; }
    bool is_bytecode_function() const noexcept {
        return type == ValueType::Function;
    }
    bool is_c_function() const noexcept {
        return type == ValueType::CFunction;
    }
    bool is_function() const noexcept {
        return is_bytecode_function() || is_c_function();
    }
    bool is_short_string() const noexcept {
        return type == ValueType::ShortString;
    }
    bool is_string() const noexcept {
        return is_short_string() || type == ValueType::String;
    }
    bool is_bytes()  const noexcept { return type == ValueType::Bytes; }
    bool is_class()  const noexcept { return type == ValueType::Class; }
    bool is_instance() const noexcept { return type == ValueType::Object; }

    // 是否是堆对象类型（需要引用计数管理）
    bool is_object() const noexcept {
        return type == ValueType::Function || type == ValueType::CFunction ||
               type == ValueType::String || type == ValueType::Bytes ||
               type == ValueType::Class || type == ValueType::Object;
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

    std::string_view as_string_view() const noexcept {
        assert(is_string());
        if (is_short_string()) {
            return std::string_view(payload);
        }
        return as_string()->data;
    }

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

    // ---- 引用计数 ----
    // 复制一个 Value（堆对象增加引用计数）
    Value retain_copy() const noexcept {
        if (is_object()) {
            as_object()->retain();
        }
        return *this;
    }

    // 释放持有的堆对象引用
    void release() noexcept {
        if (is_object()) {
            as_object()->release();
            type = ValueType::Null;
            std::memset(payload, 0, sizeof(payload));
        }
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

inline const Value* find_value_field(
    const ValueFields& fields,
    const std::string& name) {
    const auto found = fields.find(name);
    return found == fields.end() ? nullptr : &found->second;
}

inline void set_value_field(
    ValueFields& fields,
    const std::string& name,
    const Value& value) {
    if (Value* field = find_value_field(fields, name)) {
        Value copy = value.retain_copy();
        field->release();
        *field = copy;
        return;
    }
    fields.emplace(name, value.retain_copy());
}

inline void release_value_fields(ValueFields& fields) noexcept {
    for (auto& field : fields) field.second.release();
}

// Class 是可赋值的运行时值，保存共享的方法表和动态静态字段。
struct ClassObject final : Object {
    std::string class_name;
    bool newable;
    ValueFields fields;
    std::unordered_map<std::string, ClosureObject*> methods;

    explicit ClassObject(std::string name, bool can_use_new = true)
        : class_name(std::move(name)), newable(can_use_new) {}
    ~ClassObject() override;

    void add_method(std::string name, ClosureObject* closure);
    ClosureObject* find_method(const std::string& name) const;
    Value* find_field(const std::string& name);
    const Value* find_field(const std::string& name) const;
    void set_field(const std::string& name, const Value& value);
};

// Object 实例持有 Class；字段可在运行时动态添加，方法由 Class 共享。
struct ObjectInstance : Object {
    ClassObject* class_value;
    ValueFields fields;

    explicit ObjectInstance(ClassObject* source) : class_value(source) {
        assert(class_value != nullptr);
        class_value->retain();
    }

    ~ObjectInstance() override {
        release_value_fields(fields);
        class_value->release();
    }

    Value* find_field(const std::string& name) {
        return find_value_field(fields, name);
    }

    const Value* find_field(const std::string& name) const {
        return find_value_field(fields, name);
    }

    ClosureObject* find_method(const std::string& name) const {
        return class_value->find_method(name);
    }

    void set_field(const std::string& name, const Value& value) {
        set_value_field(fields, name, value);
    }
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
using FieldFunction = Value (*)(const Value& receiver, const char*& out_error);
using MethodFunction = Value (*)(
    const Value& receiver,
    const Value* arguments,
    std::size_t argument_count,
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

inline Value string_size_member(
    const Value& receiver,
    const char*& out_error) {
    out_error = nullptr;
    const std::size_t size = receiver.as_string_view().size();
    if (size > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        out_error = "string size does not fit in int";
        return Value::null();
    }
    return Value(static_cast<std::int64_t>(size));
}

inline Value string_sub_member(
    const Value& receiver,
    const Value* arguments,
    std::size_t argument_count,
    const char*& out_error) {
    if (argument_count < 1 || argument_count > 2) {
        out_error = "string.sub expects 1 or 2 arguments";
        return Value::null();
    }
    if (!arguments[0].is_int() ||
        (argument_count == 2 && !arguments[1].is_int())) {
        out_error = "string.sub indices must be int";
        return Value::null();
    }

    const std::string_view string = receiver.as_string_view();
    if (string.size() >
        static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        out_error = "string size does not fit in int";
        return Value::null();
    }
    const std::int64_t length = static_cast<std::int64_t>(string.size());
    const auto relative_index = [length](std::int64_t index) noexcept {
        return index < 0 ? length + index : index;
    };

    std::int64_t first = relative_index(arguments[0].as_int());
    std::int64_t last = argument_count == 2
        ? relative_index(arguments[1].as_int())
        : length - 1;
    if (first < 0) first = 0;
    if (last >= length) last = length - 1;

    out_error = nullptr;
    if (first > last || last < 0 || first >= length) {
        return Value::from_string("");
    }
    const std::size_t offset = static_cast<std::size_t>(first);
    const std::size_t count = static_cast<std::size_t>(last - first + 1);
    return Value::from_string(string.substr(offset, count));
}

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
    nullptr, 0, nullptr, 0,
};

inline const MemberDefinition& member_definition(ValueType type) noexcept {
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

inline const FieldDefinition* find_field(
    const MemberDefinition& definition,
    std::string_view name) noexcept {
    for (std::size_t i = 0; i < definition.field_count; ++i) {
        if (definition.fields[i].name == name) {
            return &definition.fields[i];
        }
    }
    return nullptr;
}

inline const MethodDefinition* find_method(
    const MemberDefinition& definition,
    std::string_view name) noexcept {
    for (std::size_t i = 0; i < definition.method_count; ++i) {
        if (definition.methods[i].name == name) {
            return &definition.methods[i];
        }
    }
    return nullptr;
}

// Upvalue 在函数活动时只保存栈的绝对下标；对应调用帧返回时，值被搬到
// closed 成员。使用下标而不是 Value*，不会受 Stack::slots 扩容影响。
struct UpvalueObject final : Object {
    enum class State : std::uint8_t { Open, Closed };

    State state{State::Open};
    union {
        std::size_t stack_index;
        Value closed;
    };

    explicit UpvalueObject(std::size_t index) noexcept
        : state(State::Open), stack_index(index) {}

    ~UpvalueObject() override {
        if (state == State::Closed) {
            closed.release();
            closed.~Value();
        }
    }

    bool is_open() const noexcept { return state == State::Open; }

    void close(const Value& value) {
        assert(is_open());
        Value copy = value.retain_copy();
        new (&closed) Value(copy);
        state = State::Closed;
    }

    void set_closed(const Value& value) {
        assert(!is_open());
        Value copy = value.retain_copy();
        closed.release();
        closed = copy;
    }
};

struct ClosureObject final : Object {
    enum class Kind : std::uint8_t {
        Bytecode,
        CFunction,
    };

    Kind kind;
    union {
        std::uint64_t entry;
        alang::CFunction c_function;
    };
    std::size_t arity;
    std::vector<UpvalueObject*> upvalues;

    ClosureObject(std::uint64_t entry, std::size_t arity)
        : kind(Kind::Bytecode), entry(entry), arity(arity) {}

    ClosureObject(alang::CFunction function, std::size_t arity)
        : kind(Kind::CFunction), c_function(function), arity(arity) {
        assert(c_function != nullptr);
    }

    bool is_bytecode() const noexcept { return kind == Kind::Bytecode; }
    bool is_c_function() const noexcept { return kind == Kind::CFunction; }

    ~ClosureObject() override {
        for (UpvalueObject* upvalue : upvalues) {
            upvalue->release();
        }
    }

    void add_upvalue(UpvalueObject* upvalue) {
        upvalue->retain();
        upvalues.push_back(upvalue);
    }
};

inline ClassObject::~ClassObject() {
    release_value_fields(fields);
    for (auto& method : methods) {
        method.second->release();
    }
}

inline void ClassObject::add_method(
    std::string name,
    ClosureObject* closure) {
    assert(closure != nullptr);
    closure->retain();
    const auto result = methods.emplace(std::move(name), closure);
    if (!result.second) {
        result.first->second->release();
        result.first->second = closure;
    }
}

inline ClosureObject* ClassObject::find_method(
    const std::string& name) const {
    const auto found = methods.find(name);
    return found == methods.end() ? nullptr : found->second;
}

inline Value* ClassObject::find_field(const std::string& name) {
    return find_value_field(fields, name);
}

inline const Value* ClassObject::find_field(const std::string& name) const {
    return find_value_field(fields, name);
}

inline void ClassObject::set_field(
    const std::string& name,
    const Value& value) {
    set_value_field(fields, name, value);
}

inline Value Value::from_function(ClosureObject* closure) noexcept {
    assert(closure != nullptr);
    const ValueType type = closure->is_c_function()
        ? ValueType::CFunction
        : ValueType::Function;
    return from_object(static_cast<Object*>(closure), type);
}

inline Value Value::from_function(std::uint64_t entry, std::size_t arity) {
    return from_function(new ClosureObject(entry, arity));
}

inline Value Value::from_c_function(CFunction function, std::size_t arity) {
    return from_function(new ClosureObject(function, arity));
}

inline ClosureObject* Value::as_closure() const noexcept {
    assert(is_function());
    return static_cast<ClosureObject*>(as_object());
}

inline std::uint64_t Value::as_function() const noexcept {
    assert(is_bytecode_function());
    return as_closure()->entry;
}

inline CFunction Value::as_c_function() const noexcept {
    assert(is_c_function());
    return as_closure()->c_function;
}

// ============================================================================
// 类型名字符串（调试用）
// ============================================================================
inline const char* type_name(ValueType t) noexcept {
    switch (t) {
        case ValueType::Null:   return "null";
        case ValueType::Bool:   return "bool";
        case ValueType::Int:    return "int";
        case ValueType::Float:  return "float";
        case ValueType::Function: return "function";
        case ValueType::CFunction: return "cfunction";
        case ValueType::ShortString:
        case ValueType::String: return "string";
        case ValueType::Bytes:  return "bytes";
        case ValueType::Class:  return "class";
        case ValueType::Object: return "object";
    }
    return "unknown";
}

} // namespace alang
