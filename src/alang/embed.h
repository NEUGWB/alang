#pragma once

#include "alang/value.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace alang {

enum class ArithmeticOperation : std::uint8_t {
    Add,
    Subtract,
    Multiply,
    Divide,
    IntegerDivide,
    Modulo,
};

enum class BitwiseOperation : std::uint8_t {
    And,
    Or,
    Xor,
    ShiftLeft,
    ShiftRight,
};

enum class UnaryOperation : std::uint8_t {
    Positive,
    Negative,
    BitwiseNot,
    LogicalNot,
};

enum class ComparisonOperation : std::uint8_t {
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
};

struct CallResultObject;

// Owns a GC root for the returned objects, not the objects themselves.
// VM must outlive this result; Runtime need not. The result is immutable.
class CallResult {
public:
    CallResult() = default;
    ~CallResult();
    CallResult(const CallResult&) = delete;
    CallResult& operator=(const CallResult&) = delete;
    CallResult(CallResult&& other) noexcept;
    CallResult& operator=(CallResult&& other) = delete;

    bool succeeded() const noexcept { return success; }
    explicit operator bool() const noexcept { return success; }
    const std::vector<Value>& values() const noexcept { return result_values; }
    const Value& error() const noexcept { return result_error; }
    std::string_view error_message() const noexcept;
    std::string error_trace() const;

private:
    friend class Runtime;

    CallResult(VM& machine, bool success, std::vector<Value> values = {}, Value error = Value::null());
    void release_root() noexcept;

    bool success{false};
    std::vector<Value> result_values;
    Value result_error{Value::null()};
    VM* owner{nullptr};
    CallResultObject* result_root{nullptr};
};

// High-level C++ embedding API. Runtime borrows a host-owned VM and is
// intentionally non-copyable. The VM must outlive the Runtime and every Value
// obtained from it. Bare Value results use persistent host roots until
// release/release_all; CallResult roots last only for that result's lifetime.
class Runtime {
public:
    explicit Runtime(VM& machine) noexcept : machine(machine) {}

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    Runtime(Runtime&&) = delete;
    Runtime& operator=(Runtime&&) = delete;

    Value null() const noexcept;
    Value boolean(bool value) const noexcept;
    Value integer(std::int64_t value) const noexcept;
    Value floating(double value) const noexcept;
    Value string(std::string_view value);
    Value c_function(CFunction function, std::size_t arity = 0);
    Value c_function(CFunction function, std::size_t arity, const std::vector<Value>& captures);

    // Validate and retain a low-level Value created by this Runtime's VM.
    Value root_value(const Value& value);
    void release(const Value& value) noexcept;
    void release_all() noexcept;

    Value compile(std::string_view source, std::string_view source_name = {}, bool include_debug_info = true);
    Value loadfile(std::string_view filename, bool include_debug_info = true);
    void save_bytecode_file(const Value& chunk, std::string_view filename);
    Value load_bytecode_file(std::string_view filename);
    CallResult call(const Value& function, const std::vector<Value>& arguments = {});
    // Same dispatch as receiver.name(...): fields/methods, then __get;
    // callable objects are supported and only declared method slots inject receiver.
    CallResult call_member(const Value& receiver, std::string_view name, const std::vector<Value>& arguments = {});

    CallResult arithmetic(ArithmeticOperation operation, const Value& left, const Value& right);
    CallResult bitwise(BitwiseOperation operation, const Value& left, const Value& right);
    CallResult unary(UnaryOperation operation, const Value& operand);
    CallResult compare(ComparisonOperation operation, const Value& left, const Value& right);

    Value create_class(std::string_view name, bool newable = true);
    Value create_class(std::string_view name, const Value& base, bool newable = true);
    bool set_method(const Value& class_value, std::string_view name, const Value& function);
    Value new_instance(const Value& class_value);
    Value create_object();

    std::optional<Value> global(std::string_view name);
    void set_global(std::string_view name, const Value& value);

    std::optional<Value> member(const Value& receiver, std::string_view name);
    std::optional<Value> member(const Value& receiver, const Value& key);
    bool assign(const Value& receiver, std::string_view name, const Value& value);
    bool assign(const Value& receiver, const Value& key, const Value& value);

    // Own fields only, without inherited members or metamethods. Iterators use
    // snapshots and yield keys or (key, value) pairs, including null values.
    std::optional<Value> find_field(const Value& receiver, const Value& key);
    std::optional<Value> find_field(const Value& receiver, std::string_view name);
    bool has_field(const Value& receiver, const Value& key) const;
    bool has_field(const Value& receiver, std::string_view name) const;
    bool erase_field(const Value& receiver, const Value& key);
    bool erase_field(const Value& receiver, std::string_view name);
    Value field_keys(const Value& receiver);
    Value field_items(const Value& receiver);
    // Language-level access. Unlike member/assign, these operations apply
    // normal member rules and may invoke __get/__set.
    CallResult get_member(const Value& receiver, std::string_view name);
    CallResult get_member(const Value& receiver, const Value& key);
    CallResult set_member(const Value& receiver, std::string_view name, const Value& value);
    CallResult set_member(const Value& receiver, const Value& key, const Value& value);

    Value type_of(const Value& value);
    bool is_instance_of(const Value& value, const Value& class_value) const;
    bool is_error(const Value& value) const noexcept;
    bool is_thread(const Value& value) const noexcept;
    bool freeze(const Value& value);
    bool unfreeze(const Value& value);
    Value make_error(std::string_view message);

    Value current_thread();
    Value create_thread(const Value& function);
    CallResult run_thread(const Value& thread, const std::vector<Value>& arguments = {});

    // Returns iterator state and its cached callable. Repeatedly pass both to
    // iterator_next until it succeeds with zero values.
    CallResult prepare_iterator(const Value& iterable);
    CallResult iterator_next(const Value& iterator, const Value& callable);

    // The runtime borrows these standard C streams; the host retains ownership
    // and must keep them open until they are replaced or the runtime is gone.
    void set_input(std::FILE* input);
    void set_output(std::FILE* output);
    void set_error_output(std::FILE* output);

    void collect_garbage();

    VM& vm() noexcept { return machine; }
    const VM& vm() const noexcept { return machine; }

private:
    Value export_value(const Value& value);
    CallResult failure(std::string_view message);
    CallResult failure(Thread& thread, std::string_view fallback, bool clear_error = true);
    bool owns(const Value& value) const noexcept;
    bool idle() const noexcept;

    VM& machine;
};

} // namespace alang
