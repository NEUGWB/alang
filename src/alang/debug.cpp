#include "alang/debug.h"

#include "alang/vm.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdarg>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace alang {
namespace {

bool local_is_visible(const RuntimeLocalDebugInfo& local, std::size_t pc) noexcept {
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
    const RuntimeFunctionPrototype* function = frame.prototype();
    return function != nullptr && frame.pc() < function->line_count ? function->lines[frame.pc()] : 0;
}

std::size_t bytecode_frame_depth(const Thread& thread) noexcept {
    std::size_t result = 0;
    for (const FrameInfo& frame : thread.call_stack) {
        const ClosureObject* closure = frame.closure;
        if (closure != nullptr && closure->is_bytecode()) {
            ++result;
        }
    }
    return result;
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
    // Script integers remain 64-bit even when native indices are 32-bit.
    // An unrepresentable index is absent, not a wrapped index into this frame.
    if (static_cast<std::uint64_t>(level_value.as_int()) > std::numeric_limits<std::size_t>::max() ||
        static_cast<std::uint64_t>(index_value.as_int()) > std::numeric_limits<std::size_t>::max()) {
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
    if (static_cast<std::uint64_t>(level_value.as_int()) > std::numeric_limits<std::size_t>::max() ||
        static_cast<std::uint64_t>(index_value.as_int()) > std::numeric_limits<std::size_t>::max()) {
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

Debugger::ReadResult Debugger::read(std::string& line) {
    line.clear();
    if (input == nullptr) {
        return ReadResult::Error;
    }
    for (;;) {
        const int character = std::fgetc(input);
        if (character == EOF) {
            if (std::ferror(input) != 0) {
                return ReadResult::Error;
            }
            return line.empty() ? ReadResult::End : ReadResult::Line;
        }
        if (character == '\n') {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return ReadResult::Line;
        }
        line.push_back(static_cast<char>(character));
    }
}

bool Debugger::write(std::string_view text) const noexcept {
    return output != nullptr && (text.empty() || std::fwrite(text.data(), 1, text.size(), output) == text.size()) &&
           std::fflush(output) == 0;
}

void Debugger::write_format(const char* format, ...) const {
    std::va_list arguments;
    va_start(arguments, format);
    std::va_list measured_arguments;
    va_copy(measured_arguments, arguments);
    const int length = std::vsnprintf(nullptr, 0, format, measured_arguments);
    va_end(measured_arguments);
    if (length < 0) {
        va_end(arguments);
        return;
    }
    std::vector<char> buffer(static_cast<std::size_t>(length) + 1);
    std::vsnprintf(buffer.data(), buffer.size(), format, arguments);
    va_end(arguments);
    (void)write(std::string_view(buffer.data(), static_cast<std::size_t>(length)));
}

std::size_t DebugFrameView::local_count() const noexcept {
    if (function == nullptr) {
        return 0;
    }
    std::size_t count = 0;
    for (std::size_t i = 0; i < function->local_count; ++i) {
        const RuntimeLocalDebugInfo& local = function->locals[i];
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
    for (std::size_t i = 0; i < function->local_count; ++i) {
        const RuntimeLocalDebugInfo& local = function->locals[i];
        if (!local_is_visible(local, instruction)) {
            continue;
        }
        if (index != 0) {
            --index;
            continue;
        }
        name = owner->make_string_value(local.name);
        value = stack->at(frame_base + static_cast<int>(local.slot));
        return true;
    }
    return false;
}

std::size_t DebugFrameView::upvalue_count() const noexcept {
    if (closure_value == nullptr || function == nullptr) {
        return 0;
    }
    return function->upvalue_count;
}

bool DebugFrameView::get_upvalue(std::size_t index, StringValue& name, Value& value) const {
    if (closure_value == nullptr || function == nullptr || index >= function->upvalue_count ||
        index >= closure_value->upvalue_count) {
        return false;
    }
    const UpvalueObject* upvalue = closure_value->upvalues[index];
    if (upvalue == nullptr) {
        return false;
    }
    name = owner->make_string_value(function->upvalues[index].name);
    value = upvalue->is_open() ? upvalue->open.thread->stack.at(static_cast<int>(upvalue->open.stack_index))
                               : upvalue->closed;
    return true;
}

bool get_debug_frame(const Thread& thread, std::size_t level, DebugFrameView& result) noexcept {
    const SlotBuffer<FrameInfo, 16>& frames = thread.call_stack;
    for (int i = frames.size(); i > 0; --i) {
        const int frame_index = i - 1;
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
            static_cast<std::size_t>(pc) >= closure->unit->function_prototypes[closure->function].code_size) {
            return false;
        }
        result.stack = &thread.stack;
        result.owner = thread.owner;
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
    step_mode = StepMode::Continue;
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

    const std::string_view source = frame.unit()->source_name;
    const bool breakpoint_hit = new_line && line != 0 && has_breakpoint(source, line);
    const bool step_hit = should_stop_for_step(thread, frame);
    if (!stop_at_entry && !breakpoint_hit && !step_hit) {
        return;
    }
    stop_at_entry = false;
    step_mode = StepMode::Continue;
    prompt(vm, thread, frame, breakpoint_hit);
}

bool Debugger::should_stop_for_step(const Thread& thread, const DebugFrameView& frame) const noexcept {
    if (step_mode == StepMode::Continue) {
        return false;
    }
    if (step_mode == StepMode::Instruction) {
        return true;
    }

    const std::size_t depth = bytecode_frame_depth(thread);
    if (step_mode == StepMode::Out) {
        return depth < step_depth;
    }
    if (step_mode == StepMode::LineInto && depth > step_depth) {
        return frame_line(frame) != 0;
    }
    if (depth > step_depth) {
        return false;
    }
    if (depth < step_depth) {
        return frame_line(frame) != 0;
    }

    const std::uint32_t line = frame_line(frame);
    if (line == 0) {
        return false;
    }
    return frame.unit() != step_unit || frame.prototype() != step_function || line != step_line ||
           frame.pc() <= step_pc;
}

void Debugger::start_step(StepMode mode, const Thread& thread, const DebugFrameView& frame) noexcept {
    step_mode = mode;
    step_depth = bytecode_frame_depth(thread);
    step_unit = frame.unit();
    step_function = frame.prototype();
    step_pc = frame.pc();
    step_line = frame_line(frame);
}

bool Debugger::has_breakpoint(std::string_view source, std::uint32_t line) const noexcept {
    return std::any_of(breakpoints.begin(), breakpoints.end(),
        [&](const Breakpoint& breakpoint) { return breakpoint.source == source && breakpoint.line == line; });
}

void Debugger::prompt(VM& vm, Thread& thread, const DebugFrameView& frame, bool breakpoint_hit) {
    print_location(frame, breakpoint_hit);
    while (true) {
        (void)write("(alangdb) ");
        std::string input_line;
        if (read(input_line) != ReadResult::Line) {
            (void)write("\n");
            detach();
            return;
        }

        const std::string_view line = trim(input_line);
        const std::size_t separator = line.find_first_of(" \t");
        const std::string_view command = line.substr(0, separator);
        const std::string_view argument =
            separator == std::string_view::npos ? std::string_view{} : trim(line.substr(separator + 1));
        if (command == "continue" || command == "c") {
            if (!argument.empty()) {
                (void)write("continue does not accept an argument\n");
                continue;
            }
            return;
        }
        if (command == "next" || command == "n") {
            if (!argument.empty()) {
                (void)write("next does not accept an argument\n");
                continue;
            }
            start_step(StepMode::LineOver, thread, frame);
            return;
        }
        if (command == "stepi" || command == "si") {
            if (!argument.empty()) {
                (void)write("stepi does not accept an argument\n");
                continue;
            }
            start_step(StepMode::Instruction, thread, frame);
            return;
        }
        if (command == "step" || command == "s") {
            if (!argument.empty()) {
                (void)write("step does not accept an argument\n");
                continue;
            }
            start_step(StepMode::LineInto, thread, frame);
            return;
        }
        if (command == "finish" || command == "f" || command == "out" || command == "o") {
            if (!argument.empty()) {
                (void)write("finish does not accept an argument\n");
                continue;
            }
            start_step(StepMode::Out, thread, frame);
            return;
        }
        if (command == "print" || command == "p") {
            if (argument.empty()) {
                print_variables(frame);
            } else if (argument.find_first_of(" \t") != std::string_view::npos) {
                (void)write("print expects one variable name\n");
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
            (void)write("print|p [name]       print one variable or list frame variables\n"
                        "continue|c           continue execution\n"
                        "next|n               step over one source line\n"
                        "stepi|si             execute one bytecode instruction\n"
                        "step|s               step into a function on this source line\n"
                        "finish|f             run until the current function returns\n"
                        "break|b [line]       toggle a breakpoint in the current source\n"
                        "break|b source:line  toggle a breakpoint in another source\n");
            continue;
        }
        if (!command.empty()) {
            (void)write("unknown command; use help\n");
        }
    }
}

void Debugger::print_location(const DebugFrameView& frame, bool breakpoint_hit) const {
    write_format("%s at %s:%u", breakpoint_hit ? "Breakpoint" : "Stopped", frame.unit()->source_name,
        static_cast<unsigned>(frame_line(frame)));
    const ClosureObject* closure = frame.closure();
    const RuntimeFunctionPrototype* function = frame.prototype();
    if (closure != nullptr && closure->function == 0) {
        write_format(" in chunk (pc %zu)\n", frame.pc());
    } else if (function != nullptr && function->name[0] != '\0') {
        write_format(" in function '%s' (pc %zu)\n", function->name, frame.pc());
    } else {
        write_format(" in anonymous function #%zu (pc %zu)\n", closure == nullptr ? 0 : closure->function, frame.pc());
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
        write_format("variable '%.*s' was not found\n", static_cast<int>(requested_name.size()), requested_name.data());
        return;
    }
    const std::string text = print_text(value);
    write_format("%.*s = %s\n", static_cast<int>(requested_name.size()), requested_name.data(), text.c_str());
}

void Debugger::print_variables(const DebugFrameView& frame) const {
    bool found = false;
    for (std::size_t i = 0; i < frame.local_count(); ++i) {
        StringValue name;
        Value value = Value::null();
        if (frame.get_local(i, name, value)) {
            const std::string text = print_text(value);
            write_format("%s = %s\n", name.c_str(), text.c_str());
            found = true;
        }
    }
    for (std::size_t i = 0; i < frame.upvalue_count(); ++i) {
        StringValue name;
        Value value = Value::null();
        if (frame.get_upvalue(i, name, value)) {
            const std::string text = print_text(value);
            write_format("%s = %s\n", name.c_str(), text.c_str());
            found = true;
        }
    }
    if (!found) {
        (void)write("no local or upvalue variables\n");
    }
}

void Debugger::toggle_breakpoint(const DebugFrameView& frame, std::string_view argument) {
    if (argument.empty()) {
        list_breakpoints();
        return;
    }

    std::string source(frame.unit()->source_name);
    std::string_view line_text = argument;
    const std::size_t colon = argument.rfind(':');
    if (colon != std::string_view::npos) {
        const std::string_view specified_source = trim(argument.substr(0, colon));
        if (specified_source.empty()) {
            (void)write("break expects line or source:line\n");
            return;
        }
        source.assign(specified_source);
        line_text = argument.substr(colon + 1);
    }

    std::uint32_t line = 0;
    if (!parse_line(line_text, line)) {
        (void)write("break expects a positive line number\n");
        return;
    }

    const auto existing = std::find_if(breakpoints.begin(), breakpoints.end(),
        [&](const Breakpoint& breakpoint) { return breakpoint.source == source && breakpoint.line == line; });
    if (existing == breakpoints.end()) {
        breakpoints.push_back({source, line});
        write_format("Breakpoint set at %s:%u\n", source.c_str(), static_cast<unsigned>(line));
    } else {
        breakpoints.erase(existing);
        write_format("Breakpoint removed at %s:%u\n", source.c_str(), static_cast<unsigned>(line));
    }
}

void Debugger::list_breakpoints() const {
    if (breakpoints.empty()) {
        (void)write("No breakpoints.\n");
        return;
    }
    for (const Breakpoint& breakpoint : breakpoints) {
        write_format("%s:%u\n", breakpoint.source.c_str(), static_cast<unsigned>(breakpoint.line));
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
