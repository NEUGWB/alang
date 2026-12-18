#pragma once

#include "alang/vm.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace alang {

inline constexpr char DEBUG_GLOBAL_NAME[] = "debug";

class DebugFrameView {
public:
    DebugFrameView() = default;

    const ClosureObject* closure() const noexcept { return closure_value; }

    const CompiledUnit* unit() const noexcept { return closure_value == nullptr ? nullptr : closure_value->unit; }

    const FunctionPrototype* prototype() const noexcept { return function; }

    std::size_t pc() const noexcept { return instruction; }

    int fp() const noexcept { return frame_base; }

    std::size_t local_count() const noexcept;

    bool get_local(std::size_t index, StringValue& name, Value& value) const;

    std::size_t upvalue_count() const noexcept;

    bool get_upvalue(std::size_t index, StringValue& name, Value& value) const;

private:
    friend bool get_debug_frame(const Thread& thread, std::size_t level, DebugFrameView& result) noexcept;

    const Stack* stack{nullptr};
    const ClosureObject* closure_value{nullptr};
    const FunctionPrototype* function{nullptr};
    std::size_t instruction{0};
    int frame_base{0};
};

// Levels count bytecode frames only. Level 0 is the innermost active bytecode
// frame, even when this function is called from a CFunction such as
// debug.getlocal or debug.getupvalue.
bool get_debug_frame(const Thread& thread, std::size_t level, DebugFrameView& result) noexcept;

class Debugger final {
public:
    explicit Debugger(std::FILE* input = stdin, std::FILE* output = stderr) noexcept : input(input), output(output) {}

    ~Debugger();

    Debugger(const Debugger&) = delete;

    Debugger& operator=(const Debugger&) = delete;

    void attach(Thread& thread) noexcept;

    void detach() noexcept;

private:
    struct Breakpoint {
        std::string source;
        std::uint32_t line;
    };

    static void instruction_hook(VM& vm, Thread& thread, void* context);

    void on_instruction(VM& vm, Thread& thread);

    bool has_breakpoint(std::string_view source, std::uint32_t line) const noexcept;

    void prompt(VM& vm, const DebugFrameView& frame, bool breakpoint_hit);

    void print_location(const DebugFrameView& frame, bool breakpoint_hit) const;

    void print_variable(VM& vm, const DebugFrameView& frame, std::string_view name) const;

    void print_variables(const DebugFrameView& frame) const;

    void toggle_breakpoint(const DebugFrameView& frame, std::string_view argument);

    void list_breakpoints() const;

    std::FILE* input;
    std::FILE* output;
    Thread* attached_thread{nullptr};
    std::vector<Breakpoint> breakpoints;
    const CompiledUnit* previous_unit{nullptr};
    const FunctionPrototype* previous_function{nullptr};
    std::size_t previous_pc{std::numeric_limits<std::size_t>::max()};
    std::uint32_t previous_line{0};
    bool stop_at_entry{true};
};

void register_debug(VM& vm);

} // namespace alang
