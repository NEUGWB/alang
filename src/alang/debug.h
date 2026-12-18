#pragma once

#include "alang/vm.h"

#include <cstddef>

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

void register_debug(VM& vm);

} // namespace alang
