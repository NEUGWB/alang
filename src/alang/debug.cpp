#include "alang/debug.h"

#include <cstdint>
#include <string>

namespace alang {
namespace {

bool local_is_visible(const LocalDebugInfo& local, std::size_t pc) noexcept {
    return local.start_pc <= pc && pc < local.end_pc;
}

void debug_runtime_error(VM& vm, std::string_view function, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": debug." + std::string(function) + ": " +
                     std::string(message));
}

int builtin_debug_getlocal(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2) {
        debug_runtime_error(vm, "getlocal", "expects 2 arguments");
        return 0;
    }

    const Value level_value = thread.stack.local(0);
    const Value index_value = thread.stack.local(1);
    if (!level_value.is_int() || level_value.as_int() < 0) {
        debug_runtime_error(vm, "getlocal", "level must be a non-negative int");
        return 0;
    }
    if (!index_value.is_int() || index_value.as_int() < 0) {
        debug_runtime_error(vm, "getlocal", "index must be a non-negative int");
        return 0;
    }

    DebugFrameView frame;
    if (!get_debug_frame(thread, static_cast<std::size_t>(level_value.as_int()), frame)) {
        return 0;
    }

    StringValue name;
    Value value = Value::null();
    if (!frame.get_local(static_cast<std::size_t>(index_value.as_int()), name, value)) {
        return 0;
    }
    thread.stack.set_local(0, name.as_value());
    thread.stack.set_local(1, value);
    return 2;
}

int builtin_debug_getupvalue(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2) {
        debug_runtime_error(vm, "getupvalue", "expects 2 arguments");
        return 0;
    }

    const Value level_value = thread.stack.local(0);
    const Value index_value = thread.stack.local(1);
    if (!level_value.is_int() || level_value.as_int() < 0) {
        debug_runtime_error(vm, "getupvalue", "level must be a non-negative int");
        return 0;
    }
    if (!index_value.is_int() || index_value.as_int() < 0) {
        debug_runtime_error(vm, "getupvalue", "index must be a non-negative int");
        return 0;
    }

    DebugFrameView frame;
    if (!get_debug_frame(thread, static_cast<std::size_t>(level_value.as_int()), frame)) {
        return 0;
    }

    StringValue name;
    Value value = Value::null();
    if (!frame.get_upvalue(static_cast<std::size_t>(index_value.as_int()), name, value)) {
        return 0;
    }
    thread.stack.set_local(0, name.as_value());
    thread.stack.set_local(1, value);
    return 2;
}

} // namespace

std::size_t DebugFrameView::local_count() const noexcept {
    if (function == nullptr) {
        return 0;
    }
    std::size_t count = 0;
    for (const LocalDebugInfo& local : function->locals) {
        if (local_is_visible(local, instruction)) {
            ++count;
        }
    }
    return count;
}

bool DebugFrameView::get_local(std::size_t index, StringValue& name, Value& value) const {
    if (stack == nullptr || function == nullptr) {
        return false;
    }
    for (const LocalDebugInfo& local : function->locals) {
        if (!local_is_visible(local, instruction)) {
            continue;
        }
        if (index != 0) {
            --index;
            continue;
        }
        name = local.name;
        value = stack->at(frame_base + static_cast<int>(local.slot));
        return true;
    }
    return false;
}

std::size_t DebugFrameView::upvalue_count() const noexcept {
    if (closure_value == nullptr || function == nullptr) {
        return 0;
    }
    return function->upvalues.size();
}

bool DebugFrameView::get_upvalue(std::size_t index, StringValue& name, Value& value) const {
    if (closure_value == nullptr || function == nullptr || index >= function->upvalues.size() ||
        index >= closure_value->upvalue_count) {
        return false;
    }
    const UpvalueObject* upvalue = closure_value->upvalues[index];
    if (upvalue == nullptr) {
        return false;
    }
    name = function->upvalues[index].name;
    value = upvalue->is_open() ? upvalue->open.thread->stack.at(static_cast<int>(upvalue->open.stack_index))
                               : upvalue->closed;
    return true;
}

bool get_debug_frame(const Thread& thread, std::size_t level, DebugFrameView& result) noexcept {
    const SlotBuffer<FrameInfo, 16>& frames = thread.call_stack;
    for (std::size_t i = frames.size(); i > 0; --i) {
        const std::size_t frame_index = i - 1;
        ClosureObject* closure = frames[frame_index].closure;
        if (closure == nullptr || !closure->is_bytecode() || closure->unit == nullptr) {
            continue;
        }
        if (level != 0) {
            --level;
            continue;
        }

        const int frame_base = frame_index + 1 == frames.size() ? thread.stack.fp : frames[frame_index + 1].old_fp;
        const int pc = frame_index + 1 == frames.size() ? thread.ip : frames[frame_index + 1].ret_ip - 1;
        if (pc < 0 ||
            static_cast<std::size_t>(pc) >= closure->unit->function_prototypes[closure->function].code.size()) {
            return false;
        }
        result.stack = &thread.stack;
        result.closure_value = closure;
        result.function = &closure->unit->function_prototypes[closure->function];
        result.instruction = static_cast<std::size_t>(pc);
        result.frame_base = frame_base;
        return true;
    }
    return false;
}

void register_debug(VM& vm) {
    const StringValue name = vm.make_string_value(DEBUG_GLOBAL_NAME);
    auto name_root = vm.gc.root(name.as_value());
    Value debug_value = Value::from_class(vm.make_class(name, false));
    auto debug_root = vm.gc.root(debug_value);
    ClassObject& debug = *debug_value.as_class();
    Value getlocal = vm.make_c_function(builtin_debug_getlocal, 2);
    auto getlocal_root = vm.gc.root(getlocal);
    debug.set_field(vm.make_string_value("getlocal"), getlocal);
    Value getupvalue = vm.make_c_function(builtin_debug_getupvalue, 2);
    auto getupvalue_root = vm.gc.root(getupvalue);
    debug.set_field(vm.make_string_value("getupvalue"), getupvalue);
    debug.frozen = true;
    vm.define_global(DEBUG_GLOBAL_NAME, debug_value);
}

} // namespace alang
