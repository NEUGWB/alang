#pragma once

#include "alang/stack.h"
#include "alang/value.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace alang {

inline constexpr char THREAD_GLOBAL_NAME[] = "thread";
inline constexpr char THREAD_STATE_FIELD_NAME[] = "state";

class GarbageCollector;
struct CompiledUnit;
struct VM;

// Frame metadata does not occupy value-stack slots. Arguments and locals stay
// contiguous, so return values can directly replace the arguments.
struct FrameInfo {
    int ret_ip;
    int old_fp;
    int return_slot;
    ClosureObject* old_closure;
    std::size_t old_argument_count{0};
    std::vector<Value> old_varargs;
    CompiledUnit* old_unit{nullptr};
    std::size_t old_function{0};
};

enum class ThreadState : std::uint8_t {
    Ready,
    Running,
    Suspended,
    Dead,
};

// Thread owns all mutable execution state. VM owns shared state such as the
// garbage collector, globals and the handwritten bytecode unit.
struct Thread final : ObjectInstance {
    VM* owner;
    ClosureObject* closure;
    ThreadState state;
    std::vector<FrameInfo> call_stack;
    std::unordered_map<std::size_t, UpvalueObject*> open_upvalues;
    StringValue error;
    int ip{0};
    Stack stack;
    CompiledUnit* current_unit{nullptr};
    std::size_t current_function{0};
    ClosureObject* current_closure{nullptr};
    std::size_t argument_count{0};
    std::vector<Value> varargs;
    int execution_depth{0};
    int result_count{0};
    int yield_source{0};
    int yield_fixed_count{0};
    bool yield_varargs{false};

    Thread(VM* owner, ClassObject* class_value, ClosureObject* closure = nullptr,
        ThreadState initial_state = ThreadState::Ready)
        : ObjectInstance(class_value), owner(owner), closure(closure), state(initial_state) {
        set_state(initial_state);
    }

    void trace(GarbageCollector& collector) override;

    void set_state(ThreadState value);

    void set_error(std::string_view message);

    void clear_error() noexcept { error = StringValue{}; }
};

void register_thread(VM& vm);

} // namespace alang
