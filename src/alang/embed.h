#pragma once

#include "alang/value.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace alang {

struct VM;

namespace detail {
struct RuntimeState;
struct RootNode;
} // namespace detail

// A persistent reference to an alang value. Handles are copyable and keep GC
// objects alive even when the value is not reachable from a script stack.
class Handle {
public:
    Handle() = default;

    bool valid() const noexcept { return root != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    ValueType type() const;
    bool is_null() const;
    bool is_function() const;
    bool is_class() const;
    bool is_object() const;
    bool is_string() const;
    bool is_error() const;

    bool as_bool() const;
    std::int64_t as_int() const;
    double as_float() const;
    std::string_view as_string() const;

    const Value& value() const;

private:
    friend class Runtime;

    explicit Handle(std::shared_ptr<detail::RootNode> root) : root(std::move(root)) {}

    std::shared_ptr<detail::RootNode> root;
};

struct CallResult {
    bool succeeded{false};
    std::vector<Handle> values;
    Handle error;

    explicit operator bool() const noexcept { return succeeded; }
    std::string_view error_message() const noexcept;
    std::string error_trace() const;
};

// High-level C++ embedding API. Runtime may be copied; every copy and Handle
// shares the same VM lifetime.
class Runtime {
public:
    Runtime();

    Handle null();
    Handle boolean(bool value);
    Handle integer(std::int64_t value);
    Handle floating(double value);
    Handle string(std::string_view value);
    Handle c_function(CFunction function, std::size_t arity = 0);

    Handle compile(std::string_view source);
    CallResult call(const Handle& function, const std::vector<Handle>& arguments = {});
    CallResult call_method(const Handle& receiver, std::string_view name, const std::vector<Handle>& arguments = {});

    Handle create_class(std::string_view name, const Handle& base = {}, bool newable = true);
    bool add_method(const Handle& class_value, std::string_view name, const Handle& function);
    Handle new_instance(const Handle& class_value);
    Handle create_object();

    Handle global(std::string_view name);
    void set_global(std::string_view name, const Handle& value);

    Handle member(const Handle& receiver, std::string_view name);
    bool set_member(const Handle& receiver, std::string_view name, const Handle& value);

    // The runtime borrows these standard C streams; the host retains ownership
    // and must keep them open until they are replaced or the runtime is gone.
    void set_input(std::FILE* input);
    void set_output(std::FILE* output);
    void set_error_output(std::FILE* output);

    void collect_garbage();

    VM& vm() noexcept;
    const VM& vm() const noexcept;

private:
    Handle make_handle(const Value& value);
    CallResult failure(std::string_view message);
    bool owns(const Handle& value) const noexcept;

    std::shared_ptr<detail::RuntimeState> state;
};

} // namespace alang
