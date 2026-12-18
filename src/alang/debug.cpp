#include "alang/debug.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <limits>
#include <string>

namespace alang {
namespace {

bool local_is_visible(const LocalDebugInfo& local, std::size_t pc) noexcept {
    return local.start_pc <= pc && pc < local.end_pc;
}

std::string_view trim(std::string_view value) noexcept {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())) != 0) {
        value.remove_prefix(1);
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())) != 0) {
        value.remove_suffix(1);
    }
    return value;
}

std::uint32_t frame_line(const DebugFrameView& frame) noexcept {
    const FunctionPrototype* function = frame.prototype();
    return function != nullptr && frame.pc() < function->lines.size() ? function->lines[frame.pc()] : 0;
}

bool parse_line(std::string_view text, std::uint32_t& result) noexcept {
    text = trim(text);
    std::uint32_t value = 0;
    const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value == 0) {
        return false;
    }
    result = value;
    return true;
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

Debugger::~Debugger() { detach(); }

void Debugger::attach(Thread& thread) noexcept {
    detach();
    attached_thread = &thread;
    thread.debug_hook = instruction_hook;
    thread.debug_hook_context = this;
    previous_unit = nullptr;
    previous_function = nullptr;
    previous_pc = std::numeric_limits<std::size_t>::max();
    previous_line = 0;
    stop_at_entry = true;
}

void Debugger::detach() noexcept {
    if (attached_thread != nullptr && attached_thread->debug_hook == instruction_hook &&
        attached_thread->debug_hook_context == this) {
        attached_thread->debug_hook = nullptr;
        attached_thread->debug_hook_context = nullptr;
    }
    attached_thread = nullptr;
}

void Debugger::instruction_hook(VM& vm, Thread& thread, void* context) {
    static_cast<Debugger*>(context)->on_instruction(vm, thread);
}

void Debugger::on_instruction(VM& vm, Thread& thread) {
    DebugFrameView frame;
    if (!get_debug_frame(thread, 0, frame)) {
        return;
    }

    const std::uint32_t line = frame_line(frame);
    const bool new_line = frame.unit() != previous_unit || frame.prototype() != previous_function ||
                          line != previous_line || frame.pc() <= previous_pc;
    previous_unit = frame.unit();
    previous_function = frame.prototype();
    previous_pc = frame.pc();
    previous_line = line;

    const std::string_view source = frame.unit()->source_name.view();
    const bool breakpoint_hit = new_line && line != 0 && has_breakpoint(source, line);
    if (!stop_at_entry && !breakpoint_hit) {
        return;
    }
    stop_at_entry = false;
    prompt(vm, frame, breakpoint_hit);
}

bool Debugger::has_breakpoint(std::string_view source, std::uint32_t line) const noexcept {
    return std::any_of(breakpoints.begin(), breakpoints.end(),
        [&](const Breakpoint& breakpoint) { return breakpoint.source == source && breakpoint.line == line; });
}

void Debugger::prompt(VM& vm, const DebugFrameView& frame, bool breakpoint_hit) {
    print_location(frame, breakpoint_hit);
    char buffer[4096];
    while (true) {
        std::fputs("(alangdb) ", output);
        std::fflush(output);
        if (std::fgets(buffer, static_cast<int>(sizeof(buffer)), input) == nullptr) {
            std::fputc('\n', output);
            detach();
            return;
        }

        const std::string_view line = trim(buffer);
        const std::size_t separator = line.find_first_of(" \t");
        const std::string_view command = line.substr(0, separator);
        const std::string_view argument =
            separator == std::string_view::npos ? std::string_view{} : trim(line.substr(separator + 1));
        if (command == "continue" || command == "c") {
            if (!argument.empty()) {
                std::fputs("continue does not accept an argument\n", output);
                continue;
            }
            return;
        }
        if (command == "print" || command == "p") {
            if (argument.empty()) {
                print_variables(frame);
            } else if (argument.find_first_of(" \t") != std::string_view::npos) {
                std::fputs("print expects one variable name\n", output);
            } else {
                print_variable(vm, frame, argument);
            }
            continue;
        }
        if (command == "break" || command == "b") {
            toggle_breakpoint(frame, argument);
            continue;
        }
        if (command == "help" || command == "h" || command == "?") {
            std::fputs("print|p [name]       print one variable or list frame variables\n"
                       "continue|c           continue execution\n"
                       "break|b [line]       toggle a breakpoint in the current source\n"
                       "break|b source:line  toggle a breakpoint in another source\n",
                output);
            continue;
        }
        if (!command.empty()) {
            std::fputs("unknown command; use help\n", output);
        }
    }
}

void Debugger::print_location(const DebugFrameView& frame, bool breakpoint_hit) const {
    std::fprintf(output, "%s at %s:%u", breakpoint_hit ? "Breakpoint" : "Stopped", frame.unit()->source_name.c_str(),
        static_cast<unsigned>(frame_line(frame)));
    const ClosureObject* closure = frame.closure();
    const FunctionPrototype* function = frame.prototype();
    if (closure != nullptr && closure->function == 0) {
        std::fputs(" in chunk\n", output);
    } else if (function != nullptr && !function->name.empty()) {
        std::fprintf(output, " in function '%s'\n", function->name.c_str());
    } else {
        std::fprintf(output, " in anonymous function #%zu\n", closure == nullptr ? 0 : closure->function);
    }
}

void Debugger::print_variable(VM& vm, const DebugFrameView& frame, std::string_view requested_name) const {
    StringValue name;
    Value value = Value::null();
    bool found = false;
    for (std::size_t i = 0; i < frame.local_count(); ++i) {
        StringValue candidate_name;
        Value candidate_value = Value::null();
        if (frame.get_local(i, candidate_name, candidate_value) && candidate_name.view() == requested_name) {
            name = candidate_name;
            value = candidate_value;
            found = true;
        }
    }
    if (!found) {
        for (std::size_t i = 0; i < frame.upvalue_count(); ++i) {
            if (frame.get_upvalue(i, name, value) && name.view() == requested_name) {
                found = true;
                break;
            }
        }
    }
    if (!found) {
        const Value* global = vm.find_global(requested_name);
        if (global != nullptr) {
            value = *global;
            found = true;
        }
    }
    if (!found) {
        std::fprintf(output, "variable '%.*s' was not found\n", static_cast<int>(requested_name.size()),
            requested_name.data());
        return;
    }
    const std::string text = print_text(value);
    std::fprintf(output, "%.*s = %s\n", static_cast<int>(requested_name.size()), requested_name.data(), text.c_str());
}

void Debugger::print_variables(const DebugFrameView& frame) const {
    bool found = false;
    for (std::size_t i = 0; i < frame.local_count(); ++i) {
        StringValue name;
        Value value = Value::null();
        if (frame.get_local(i, name, value)) {
            const std::string text = print_text(value);
            std::fprintf(output, "%s = %s\n", name.c_str(), text.c_str());
            found = true;
        }
    }
    for (std::size_t i = 0; i < frame.upvalue_count(); ++i) {
        StringValue name;
        Value value = Value::null();
        if (frame.get_upvalue(i, name, value)) {
            const std::string text = print_text(value);
            std::fprintf(output, "%s = %s\n", name.c_str(), text.c_str());
            found = true;
        }
    }
    if (!found) {
        std::fputs("no local or upvalue variables\n", output);
    }
}

void Debugger::toggle_breakpoint(const DebugFrameView& frame, std::string_view argument) {
    if (argument.empty()) {
        list_breakpoints();
        return;
    }

    std::string source(frame.unit()->source_name.view());
    std::string_view line_text = argument;
    const std::size_t colon = argument.rfind(':');
    if (colon != std::string_view::npos) {
        const std::string_view specified_source = trim(argument.substr(0, colon));
        if (specified_source.empty()) {
            std::fputs("break expects line or source:line\n", output);
            return;
        }
        source.assign(specified_source);
        line_text = argument.substr(colon + 1);
    }

    std::uint32_t line = 0;
    if (!parse_line(line_text, line)) {
        std::fputs("break expects a positive line number\n", output);
        return;
    }

    const auto existing = std::find_if(breakpoints.begin(), breakpoints.end(),
        [&](const Breakpoint& breakpoint) { return breakpoint.source == source && breakpoint.line == line; });
    if (existing == breakpoints.end()) {
        breakpoints.push_back({source, line});
        std::fprintf(output, "Breakpoint set at %s:%u\n", source.c_str(), static_cast<unsigned>(line));
    } else {
        breakpoints.erase(existing);
        std::fprintf(output, "Breakpoint removed at %s:%u\n", source.c_str(), static_cast<unsigned>(line));
    }
}

void Debugger::list_breakpoints() const {
    if (breakpoints.empty()) {
        std::fputs("No breakpoints.\n", output);
        return;
    }
    for (const Breakpoint& breakpoint : breakpoints) {
        std::fprintf(output, "%s:%u\n", breakpoint.source.c_str(), static_cast<unsigned>(breakpoint.line));
    }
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
