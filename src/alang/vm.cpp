#include "alang/bytecode_file.h"
#include "alang/vm.h"

#include "alang/array.h"
#include "alang/compiler.h"
#include "alang/debug.h"
#include "alang/loader.h"
#include "alang/string.h"
#include "alang/type.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <utility>

#define ALANG_STRINGIFY_DETAIL(value) #value
#define ALANG_STRINGIFY(value) ALANG_STRINGIFY_DETAIL(value)

namespace alang {

namespace {

class ErrorSink {
public:
    explicit ErrorSink(Thread& thread) : thread(thread) {}

    ErrorSink& operator=(std::string_view message) {
        thread.set_error(message);
        return *this;
    }

    bool empty() const noexcept { return thread.error.empty(); }

private:
    Thread& thread;
};

class ExecutionScope {
public:
    explicit ExecutionScope(Thread& thread) : thread(thread) { ++thread.execution_depth; }

    ~ExecutionScope() {
        assert(thread.execution_depth > 0);
        --thread.execution_depth;
    }

private:
    Thread& thread;
};

std::string host_string(const StringValue& value) { return std::string(value.view()); }

struct SourceLocation {
    std::string_view source;
    std::uint32_t line;
};

bool source_location(const CompiledUnit* unit, std::size_t function, int instruction, SourceLocation& result) {
    if (unit == nullptr || function >= unit->function_prototype_count || instruction < 0) {
        return false;
    }
    const RuntimeFunctionPrototype& prototype = unit->function_prototypes[function];
    const std::size_t pc = static_cast<std::size_t>(instruction);
    if (pc >= prototype.line_count || prototype.lines[pc] == 0 || unit->source_name[0] == '\0') {
        return false;
    }
    result = {unit->source_name, prototype.lines[pc]};
    return true;
}

bool append_error_source_frame(
    VM& vm, ErrorObject& error, const CompiledUnit* unit, std::size_t function, int instruction) {
    if (unit == nullptr || function >= unit->function_prototype_count || unit->source_name[0] == '\0') {
        return false;
    }
    SourceLocation location;
    const bool has_location = source_location(unit, function, instruction, location);
    ErrorFrame frame;
    frame.kind = function == 0 ? ErrorFrameKind::Chunk : ErrorFrameKind::Function;
    frame.source = vm.make_string_value(has_location ? location.source : std::string_view("<unknown>"));
    auto source_root = vm.gc.root(frame.source.as_value());
    if (has_location) {
        frame.function = vm.make_string_value(unit->function_prototypes[function].name);
        frame.line = location.line;
    }
    frame.function_index = static_cast<std::uint32_t>(function);
    error.append_frame(frame);
    return true;
}

void append_error_c_function_frame(ErrorObject& error, const ClosureObject* closure) {
    if (closure == nullptr || !closure->is_c_function()) {
        return;
    }
    ErrorFrame frame;
    frame.kind = ErrorFrameKind::CFunction;
    frame.c_function = reinterpret_cast<std::uintptr_t>(closure->c_function);
    error.append_frame(frame);
}

bool append_error_source_frame(VM& vm, ErrorObject& error, const ClosureObject* closure, int instruction) {
    return closure != nullptr && append_error_source_frame(vm, error, closure->unit, closure->function, instruction);
}

const Value* dynamic_object_metamethod(const Value& value, MetaMethod method) noexcept {
    if (value.is_instance()) {
        return value.as_instance()->find_metamethod(method);
    }
    if (value.is_plain_object()) {
        return value.as_plain_object()->find_metamethod(method);
    }
    return nullptr;
}

} // namespace

std::string version_string() {
    std::string result = "alang 0.1.0 (" __DATE__ ", " __TIME__ ") [";
#if defined(_MSC_VER)
    result += "MSC v." ALANG_STRINGIFY(_MSC_VER);
#elif defined(__clang__)
    result += "Clang " __clang_version__;
#elif defined(__GNUC__)
    result += "GCC " __VERSION__;
#else
    result += "unknown compiler";
#endif

#if defined(_M_X64) || defined(__x86_64__)
    result += " 64 bit (AMD64)";
#elif defined(_M_IX86) || defined(__i386__)
    result += " 32 bit (x86)";
#elif defined(_M_ARM64) || defined(__aarch64__)
    result += " 64 bit (ARM64)";
#endif

#if defined(_WIN32)
    result += "] on win32";
#elif defined(__APPLE__)
    result += "] on darwin";
#elif defined(__linux__)
    result += "] on linux";
#else
    result += "]";
#endif
    return result;
}

std::string value_text(const Value& v) {
    char buffer[128];
    switch (v.type) {
        case ValueType::Null:
            return "type=null null";
        case ValueType::Bool:
            return std::string("type=bool ") + (v.as_bool() ? "true" : "false");
        case ValueType::Int:
            std::snprintf(buffer, sizeof(buffer), "type=int %lld", (long long)v.as_int());
            return buffer;
        case ValueType::Float:
            std::snprintf(buffer, sizeof(buffer), "type=float %f", v.as_float());
            return buffer;
        case ValueType::Function:
            std::snprintf(buffer, sizeof(buffer), "type=function function@%llu",
                (unsigned long long)v.function_entry());
            return buffer;
        case ValueType::CFunction:
            std::snprintf(buffer, sizeof(buffer), "type=cfunction cfunction@0x%llx",
                static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(v.as_c_function())));
            return buffer;
        case ValueType::ShortString:
        case ValueType::String:
            return "type=string \"" + std::string(v.as_string_view()) + "\"";
        case ValueType::Class:
            return "type=class class " + host_string(v.as_class()->class_name);
        case ValueType::Object:
            return "type=object object of " + host_string(v.as_instance()->class_value->class_name);
        case ValueType::PlainObject:
            return "type=object object";
        case ValueType::GCObject:
            return "type=internal GC object";
    }
    return "type=unknown ?";
}

std::string print_text(const Value& value) {
    char buffer[128];
    switch (value.type) {
        case ValueType::Null:
            return "null";
        case ValueType::Bool:
            return value.as_bool() ? "true" : "false";
        case ValueType::Int:
            std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(value.as_int()));
            return buffer;
        case ValueType::Float:
            std::snprintf(buffer, sizeof(buffer), "%.15g", value.as_float());
            return buffer;
        case ValueType::Function:
            std::snprintf(buffer, sizeof(buffer), "function@%llu",
                static_cast<unsigned long long>(value.function_entry()));
            return buffer;
        case ValueType::CFunction:
            std::snprintf(buffer, sizeof(buffer), "cfunction@0x%llx",
                static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(value.as_c_function())));
            return buffer;
        case ValueType::ShortString:
        case ValueType::String:
            return std::string(value.as_string_view());
        case ValueType::Class:
            return "class " + host_string(value.as_class()->class_name);
        case ValueType::Object:
            return "object of " + host_string(value.as_instance()->class_value->class_name);
        case ValueType::PlainObject:
            return "object";
        case ValueType::GCObject:
            return "internal GC object";
    }
    return "?";
}

Value bool_eval(const Value& value, const char*& out_error) {
    out_error = nullptr;
    switch (value.type) {
        case ValueType::Null:
            return Value(false);
        case ValueType::Bool:
            return Value(value.as_bool());
        case ValueType::ShortString:
        case ValueType::String:
            return Value(!value.as_string_view().empty());
        case ValueType::Class:
        case ValueType::Object:
        case ValueType::PlainObject:
            // The VM checks __bool before using this built-in fallback.
            return Value(true);
        case ValueType::Function:
        case ValueType::CFunction:
            return Value(true);
        case ValueType::GCObject:
            out_error = "internal GC object cannot be converted to bool";
            return Value::null();
        case ValueType::Int:
        case ValueType::Float:
            out_error = "number cannot be converted to bool";
            return Value::null();
    }
    out_error = "value cannot be converted to bool";
    return Value::null();
}

namespace {

template <typename T> Value arithmetic_add(T left, T right, const char*&) { return Value(left + right); }

template <typename T> Value arithmetic_subtract(T left, T right, const char*&) { return Value(left - right); }

template <typename T> Value arithmetic_multiply(T left, T right, const char*&) { return Value(left * right); }

template <typename T> Value arithmetic_divide(T left, T right, const char*& out_error) {
    if (right == T{}) {
        out_error = "division by zero";
        return Value::null();
    }
    return Value(left / right);
}

template <typename T> Value arithmetic_floor_divide(T left, T right, const char*& out_error) {
    if (right == T{}) {
        out_error = "division by zero";
        return Value::null();
    }
    if constexpr (std::is_integral<T>::value) {
        if (left == std::numeric_limits<T>::min() && right == -1) {
            out_error = "integer division overflow";
            return Value::null();
        }
        T quotient = left / right;
        const T remainder = left % right;
        if (remainder != 0 && ((remainder < 0) != (right < 0))) {
            --quotient;
        }
        return Value(quotient);
    } else {
        return Value(std::floor(left / right));
    }
}

template <typename T> Value arithmetic_modulo(T left, T right, const char*& out_error) {
    if (right == T{}) {
        out_error = "division by zero";
        return Value::null();
    }
    if constexpr (std::is_integral<T>::value) {
        if (left == std::numeric_limits<T>::min() && right == -1) {
            out_error = "integer division overflow";
            return Value::null();
        }
        T quotient = left / right;
        const T remainder = left % right;
        if (remainder != 0 && ((remainder < 0) != (right < 0))) {
            --quotient;
        }
        return Value(left - quotient * right);
    } else {
        const T quotient = std::floor(left / right);
        return Value(left - quotient * right);
    }
}

template <auto IntegerOperation, auto FloatingOperation>
Value _arith_eval(const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    const uint8_t operand_types = value_type_bits(lhs.type) | value_type_bits(rhs.type);
    if (operand_types != value_type_bits(ValueType::Float)) {
        return IntegerOperation(lhs.as_int(), rhs.as_int(), out_error);
    }

    const double left = lhs.is_float() ? lhs.as_float() : static_cast<double>(lhs.as_int());
    const double right = rhs.is_float() ? rhs.as_float() : static_cast<double>(rhs.as_int());
    return FloatingOperation(left, right, out_error);
}

} // namespace

template <Op operation> Value _bit_eval(const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    const std::int64_t left = lhs.as_int();
    const std::int64_t right = rhs.as_int();
    if constexpr (operation == Op::BitAnd) {
        return Value(left & right);
    } else if constexpr (operation == Op::BitOr) {
        return Value(left | right);
    } else if constexpr (operation == Op::BitXor) {
        return Value(left ^ right);
    } else {
        if (right < 0 || right >= 64) {
            out_error = "shift count must be between 0 and 63";
            return Value::null();
        }
        if constexpr (operation == Op::Shl) {
            return Value(left << right);
        } else {
            return Value(left >> right);
        }
    }
}

template <Op operation> Value _unary_eval(const Value& operand, const char*& out_error) {
    out_error = nullptr;
    if constexpr (operation == Op::Positive) {
        return operand.is_int() ? Value(operand.as_int()) : Value(operand.as_float());
    } else if constexpr (operation == Op::Negative) {
        if (operand.is_int()) {
            if (operand.as_int() == std::numeric_limits<std::int64_t>::min()) {
                out_error = "integer negation overflow";
                return Value::null();
            }
            return Value(-operand.as_int());
        }
        return Value(-operand.as_float());
    } else {
        static_assert(operation == Op::BitNot, "unsupported built-in unary operation");
        return Value(~operand.as_int());
    }
}

ComparisonOrder compare_int_float(std::int64_t integer, double floating) noexcept {
    if (std::isnan(floating)) {
        return ComparisonOrder::Unordered;
    }

    constexpr double int64_min = -9223372036854775808.0;
    constexpr double int64_limit = 9223372036854775808.0;
    if (floating < int64_min) {
        return ComparisonOrder::Greater;
    }
    if (floating >= int64_limit) {
        return ComparisonOrder::Less;
    }

    const std::int64_t truncated = static_cast<std::int64_t>(floating);
    if (integer < truncated) {
        return ComparisonOrder::Less;
    }
    if (integer > truncated) {
        return ComparisonOrder::Greater;
    }

    const double integral = static_cast<double>(truncated);
    if (floating == integral) {
        return ComparisonOrder::Equal;
    }
    return floating > integral ? ComparisonOrder::Less : ComparisonOrder::Greater;
}

ComparisonOrder compare_numeric(const Value& lhs, const Value& rhs) noexcept {
    if (lhs.is_int() && rhs.is_int()) {
        const std::int64_t left = lhs.as_int();
        const std::int64_t right = rhs.as_int();
        return left < right ? ComparisonOrder::Less : left > right ? ComparisonOrder::Greater : ComparisonOrder::Equal;
    }
    if (lhs.is_int()) {
        return compare_int_float(lhs.as_int(), rhs.as_float());
    }
    if (rhs.is_int()) {
        const ComparisonOrder order = compare_int_float(rhs.as_int(), lhs.as_float());
        return order == ComparisonOrder::Less      ? ComparisonOrder::Greater
               : order == ComparisonOrder::Greater ? ComparisonOrder::Less
                                                : order;
    }

    const double left = lhs.as_float();
    const double right = rhs.as_float();
    if (std::isnan(left) || std::isnan(right)) {
        return ComparisonOrder::Unordered;
    }
    return left < right ? ComparisonOrder::Less : left > right ? ComparisonOrder::Greater : ComparisonOrder::Equal;
}

bool values_equal(const Value& lhs, const Value& rhs) {
    const bool numeric = both_number_types(lhs.type, rhs.type);
    if (numeric) {
        return compare_numeric(lhs, rhs) == ComparisonOrder::Equal;
    }
    if (lhs.is_string() && rhs.is_string()) {
        return lhs.as_string_view() == rhs.as_string_view();
    }
    if (lhs.type != rhs.type) {
        return false;
    }

    switch (lhs.type) {
        case ValueType::Null:
            return true;
        case ValueType::Bool:
            return lhs.as_bool() == rhs.as_bool();
        case ValueType::Function:
        case ValueType::CFunction:
            return lhs.as_closure() == rhs.as_closure();
        case ValueType::Class:
        case ValueType::Object:
        case ValueType::PlainObject:
        case ValueType::GCObject:
            return lhs.as_object() == rhs.as_object();
        case ValueType::Int:
        case ValueType::Float:
        case ValueType::ShortString:
        case ValueType::String:
            return false;
    }
    return false;
}

template <Op operation> Value _cmp_eval(const Value& lhs, const Value& rhs) {
    if constexpr (operation == Op::Eq) {
        return Value(values_equal(lhs, rhs));
    } else if constexpr (operation == Op::Ne) {
        return Value(!values_equal(lhs, rhs));
    } else {
        if (both_number_types(lhs.type, rhs.type)) {
            const ComparisonOrder order = compare_numeric(lhs, rhs);
            if constexpr (operation == Op::Lt) {
                return Value(order == ComparisonOrder::Less);
            } else if constexpr (operation == Op::Le) {
                return Value(order == ComparisonOrder::Less || order == ComparisonOrder::Equal);
            } else if constexpr (operation == Op::Gt) {
                return Value(order == ComparisonOrder::Greater);
            } else {
                return Value(order == ComparisonOrder::Greater || order == ComparisonOrder::Equal);
            }
        }

        const std::string_view left = lhs.as_string_view();
        const std::string_view right = rhs.as_string_view();
        if constexpr (operation == Op::Lt) {
            return Value(left < right);
        } else if constexpr (operation == Op::Le) {
            return Value(left <= right);
        } else if constexpr (operation == Op::Gt) {
            return Value(left > right);
        } else {
            return Value(left >= right);
        }
    }
}

int builtin_print(VM& vm) {
    Thread& thread = *vm.current_thread();
    std::FILE* output = vm.output();
    for (std::size_t i = 0; i < thread.argument_count(); ++i) {
        const std::string text = print_text(thread.stack.local(static_cast<int>(i)));
        if ((i != 0 && std::fputc('\t', output) == EOF) ||
            (!text.empty() && std::fwrite(text.data(), 1, text.size(), output) != text.size())) {
            thread.set_error("ip=" + std::to_string(thread.ip) + ": print failed");
            return 0;
        }
    }
    if (std::fputc('\n', output) == EOF) {
        thread.set_error("ip=" + std::to_string(thread.ip) + ": print failed");
    }
    return 0;
}

int builtin_gc(VM& vm) {
    vm.gc.collect();
    return 0;
}

int builtin_call(VM& vm) {
    Thread& thread = *vm.current_thread();
    Stack& stack = thread.stack;
    const int argument_count = static_cast<int>(thread.argument_count());
    const int saved_top = stack.size();
    const int function_slot = saved_top;

    // local(0) is null when call() has no arguments, so an absent or invalid
    // target is handled like every other protected call failure.
    stack.push(stack.local(0));
    for (int index = 1; index < argument_count; ++index) {
        stack.push(stack.local(index));
    }

    int result_count = 0;
    if (vm.call_from_c_function(function_slot, std::max(argument_count - 1, 0), result_count)) {
        vm.move_stack_values(thread, function_slot, stack.fp, result_count);
        stack.truncate(std::max(saved_top, stack.fp + result_count));
        return result_count;
    }

    ErrorObject* captured = thread.error.get();
    assert(captured != nullptr);
    stack.truncate(saved_top);
    stack.set_local(0, Value::from_instance(captured));
    thread.clear_error();
    return 1;
}

VM::VM() : gc(*this), globals(gc), imported_modules(gc) {
    register_types(*this);
    const StringValue thread_class_name = make_string_value(THREAD_GLOBAL_NAME);
    auto thread_class_name_root = gc.root(thread_class_name.as_value());
    thread_class = make_class(thread_class_name, false);
    main_thread = gc.allocate<Thread>(this, thread_class, nullptr, ThreadState::Running);
    active_thread = main_thread;
    register_error(*this);
    register_array(*this);
    define_global(VERSION_GLOBAL_NAME, make_string(version_string()));
    define_global(PRINT_GLOBAL_NAME, make_c_function(builtin_print, 0));
    define_global(CALL_GLOBAL_NAME, make_c_function(builtin_call, 1));
    define_global(GC_GLOBAL_NAME, make_c_function(builtin_gc, 0));
    register_loaders(*this);
    register_string(*this);
    register_thread(*this);
    register_debug(*this);
}

VM::~VM() = default;

CompiledUnit* VM::pack_compiled_unit(const CompiledUnitBuilder& builder) {
    const std::size_t extra_size = CompiledUnit::extra_size(builder);
    const CompiledUnitBuilder* previous = compiling_unit;
    compiling_unit = &builder;
    try {
        CompiledUnit* unit = allocate_extra<CompiledUnit>(extra_size);
        unit->fill(builder);
        compiling_unit = previous;
        return unit;
    } catch (...) {
        compiling_unit = previous;
        throw;
    }
}

void VM::set_input(std::FILE* file) {
    if (file == nullptr) {
        throw std::invalid_argument("VM input FILE must not be null");
    }
    input_file = file;
}

void VM::set_output(std::FILE* file) {
    if (file == nullptr) {
        throw std::invalid_argument("VM output FILE must not be null");
    }
    output_file = file;
}

void VM::set_error_output(std::FILE* file) {
    if (file == nullptr) {
        throw std::invalid_argument("VM error FILE must not be null");
    }
    error_file = file;
}

void VM::set_call_depth_limit(std::size_t limit) {
    if (limit == 0 || limit > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::invalid_argument("VM call depth limit must be between 1 and INT_MAX");
    }
    call_depth_limit_value = limit;
}

bool VM::check_call_depth(Thread& thread) {
    if (static_cast<std::size_t>(thread.call_stack.size()) < call_depth_limit_value) {
        return true;
    }
    thread.set_error("ip=" + std::to_string(thread.ip) + ": call stack overflow (limit " +
                     std::to_string(call_depth_limit_value) + ")");
    return false;
}

void VM::define_global(std::string_view name, const Value& value) {
    const Value rooted_value = value;
    auto value_root = gc.root(rooted_value);
    const StringValue global_name = make_string_value(name);
    set_value_field(globals, global_name, rooted_value);
}

int VM::loadstring(std::string_view source, std::string_view source_name, bool include_debug_info) {
    std::string generated_name;
    if (source_name.empty()) {
        generated_name = "<dostring:" + std::to_string(next_string_source++) + ">";
        source_name = generated_name;
    }
    try {
        StatementList statements = Parser(source).parse_program();
        Compiler compiler(*this, include_debug_info);
        return compiler.compile(statements, source_name);
    } catch (const ParseError& error) {
        throw ParseError(source_name, error.line(), error.column(), error.message(), error.incomplete());
    }
}

int VM::loadfile(std::string_view filename, bool include_debug_info) {
    if (filename.find('\0') != std::string_view::npos) {
        throw std::runtime_error("file name contains a null byte");
    }
    if (is_bytecode_file(filename)) {
        return load_bytecode_file(filename);
    }
    // Keep a stable, file-backed source name for relative imports even if the
    // embedding host changes its working directory after loading this chunk.
    const std::string path =
        std::filesystem::weakly_canonical(std::filesystem::absolute(std::filesystem::path(filename))).string();
    std::FILE* input = std::fopen(path.c_str(), "rb");
    if (input == nullptr) {
        throw std::runtime_error("cannot open file '" + std::string(filename) + "'");
    }

    std::string source;
    std::array<char, 4096> buffer{};
    try {
        for (;;) {
            const std::size_t count = std::fread(buffer.data(), 1, buffer.size(), input);
            source.append(buffer.data(), count);
            if (count != buffer.size()) {
                if (std::ferror(input) != 0) {
                    throw std::runtime_error("cannot read file '" + path + "'");
                }
                break;
            }
        }
    } catch (...) {
        std::fclose(input);
        throw;
    }
    if (std::fclose(input) != 0) {
        throw std::runtime_error("cannot close file '" + path + "'");
    }
    return loadstring(source, path, include_debug_info);
}

ErrorObject* VM::make_error(std::string_view message) {
    const StringValue text = make_string_value(message);
    auto text_root = gc.root(text.as_value());
    ErrorObject* result = allocate<ErrorObject>(error_class, text);
    auto result_root = gc.root(result);
    result->set_field(make_string_value(ERROR_MESSAGE_FIELD_NAME), text.as_value());
    result->frozen = true;
    return result;
}

ErrorObject* VM::make_error(const Thread& thread, std::string_view message) {
    int instruction = thread.ip;
    constexpr std::string_view ip_prefix = "ip=";
    if (message.substr(0, ip_prefix.size()) == ip_prefix) {
        std::size_t offset = ip_prefix.size();
        int parsed = 0;
        bool has_digit = false;
        while (offset < message.size() && message[offset] >= '0' && message[offset] <= '9') {
            has_digit = true;
            parsed = parsed * 10 + (message[offset] - '0');
            ++offset;
        }
        if (has_digit && offset + 2 <= message.size() && message.substr(offset, 2) == ": ") {
            instruction = parsed;
            message.remove_prefix(offset + 2);
        }
    }

    ErrorObject* result = make_error(message);
    auto result_root = gc.root(result);
    attach_error_trace(*result, thread, instruction);
    return result;
}

void VM::attach_error_trace(ErrorObject& error, const Thread& thread, int instruction) {
    if (error.frame_count() != 0) {
        return;
    }
    if (!thread.call_stack.empty()) {
        auto error_root = gc.root(&error);
        if (error.frames != nullptr) {
            gc.release_linked(std::exchange(error.frames, nullptr));
        }
        const std::size_t capacity = static_cast<std::size_t>(thread.call_stack.size());
        error.frames = allocate_extra<SlotBufferObject<ErrorFrame>>(
            SlotBufferObject<ErrorFrame>::extra_size(capacity), capacity);
        const FrameInfo& current = thread.call_stack.back();
        append_error_c_function_frame(error, current.closure);
        if (current.closure != nullptr && current.closure->is_bytecode()) {
            append_error_source_frame(*this, error, current.closure, instruction);
        }

        for (std::size_t i = thread.call_stack.size(); i > 1; --i) {
            const FrameInfo& callee = thread.call_stack[i - 1];
            const FrameInfo& caller = thread.call_stack[i - 2];
            append_error_c_function_frame(error, caller.closure);
            if (caller.closure != nullptr && caller.closure->is_bytecode()) {
                const int caller_instruction = callee.ret_ip - 1;
                append_error_source_frame(*this, error, caller.closure, caller_instruction);
            }
        }
    }
}

bool VM::is_error(const Value& value) const noexcept {
    return value.is_instance() && dynamic_cast<const ErrorObject*>(value.as_instance()) != nullptr;
}

void VM::retain_host_value(const Value& value) {
    if (!value.is_gc_object()) {
        return;
    }
    const auto found = std::find_if(retained_host_values.begin(), retained_host_values.end(),
        [&](const Value& item) { return item.type == value.type && item.as_object() == value.as_object(); });
    if (found == retained_host_values.end()) {
        retained_host_values.push_back(value);
    }
}

void VM::release_host_value(const Value& value) noexcept {
    if (!value.is_gc_object()) {
        return;
    }
    const auto found = std::find_if(retained_host_values.begin(), retained_host_values.end(),
        [&](const Value& item) { return item.type == value.type && item.as_object() == value.as_object(); });
    if (found != retained_host_values.end()) {
        const int index = static_cast<int>(found - retained_host_values.begin());
        retained_host_values.erase(index, index + 1);
    }
}

Thread* VM::create_thread(ClosureObject* closure) {
    if (closure == nullptr) {
        return nullptr;
    }
    auto closure_root = gc.root(closure);
    return allocate<Thread>(this, thread_class, closure);
}

Value VM::make_function(CompiledUnit* unit, std::size_t function, std::uint64_t entry) {
    if (unit == nullptr || function >= unit->function_prototype_count) {
        throw std::out_of_range("function prototype is outside compiled unit");
    }
    const RuntimeFunctionPrototype& prototype = unit->function_prototypes[function];
    if (entry >= prototype.code_size) {
        throw std::out_of_range("function entry is outside bytecode");
    }
    if (prototype.upvalue_count != 0) {
        throw std::invalid_argument("capturing function requires an enclosing closure");
    }
    return Value::from_function(allocate_extra<ClosureObject>(0, unit, function, entry, prototype.arity,
        prototype.variadic, 0));
}

Value VM::make_c_function(CFunction function, std::size_t arity, const Value* captures, std::size_t capture_count) {
    if (function == nullptr) {
        throw std::invalid_argument("C function must not be null");
    }
    if (capture_count != 0 && captures == nullptr) {
        throw std::invalid_argument("C function captures must not be null");
    }

    auto captures_root = gc.root(captures, capture_count);

    ClosureObject* closure =
        allocate_extra<ClosureObject>(ClosureObject::extra_size(capture_count), function, arity, capture_count);
    auto closure_root = gc.root(closure);
    for (std::size_t i = 0; i < capture_count; ++i) {
        closure->set_upvalue(i, allocate<UpvalueObject>(captures[i]));
    }
    return Value::from_function(closure);
}

UpvalueObject* VM::capture_upvalue(std::size_t stack_index) {
    auto& open_upvalues = active_thread->open_upvalues;
    int first = 0;
    int last = open_upvalues.size();
    while (first < last) {
        const int middle = first + (last - first) / 2;
        if (open_upvalues[middle].stack_index < stack_index) {
            first = middle + 1;
        } else {
            last = middle;
        }
    }
    if (first < open_upvalues.size() && open_upvalues[first].stack_index == stack_index) {
        return open_upvalues[first].upvalue;
    }
    UpvalueObject* upvalue = allocate<UpvalueObject>(active_thread, stack_index);
    open_upvalues.push_back({stack_index, upvalue});
    for (int index = open_upvalues.size() - 1; index > first; --index) {
        open_upvalues[index] = open_upvalues[index - 1];
    }
    open_upvalues[first] = {stack_index, upvalue};
    return upvalue;
}

void VM::close_upvalues(std::size_t first_stack_index) { close_upvalues(*active_thread, first_stack_index); }

void VM::close_upvalues(Thread& thread, std::size_t first_stack_index) {
    auto& open_upvalues = thread.open_upvalues;
    Stack& stack = thread.stack;
    while (!open_upvalues.empty() && open_upvalues.back().stack_index >= first_stack_index) {
        const OpenUpvalueEntry entry = open_upvalues.back();
        entry.upvalue->close(stack.at(static_cast<int>(entry.stack_index)));
        open_upvalues.pop_back();
    }
}

ClosureObject* VM::instantiate_closure(CompiledUnit* unit, std::size_t function) {
    Stack& stack = active_thread->stack;
    ClosureObject* current_closure = active_thread->current_closure();
    const RuntimeFunctionPrototype& prototype = unit->function_prototypes[function];

    const std::size_t upvalue_count = prototype.upvalue_count;
    ClosureObject* closure = allocate_extra<ClosureObject>(ClosureObject::extra_size(upvalue_count), unit, function,
        prototype.entry, prototype.arity, prototype.variadic, upvalue_count);
    auto root = gc.root(closure);
    for (std::size_t i = 0; i < upvalue_count; ++i) {
        const RuntimeUpvalueDescriptor& descriptor = prototype.upvalues[i];
        UpvalueObject* upvalue = nullptr;
        if (descriptor.from_local) {
            upvalue = capture_upvalue(static_cast<std::size_t>(stack.fp) + descriptor.index);
        } else {
            upvalue = current_closure->upvalues[descriptor.index];
        }
        closure->set_upvalue(i, upvalue);
    }
    return closure;
}

bool VM::begin_code_call(Thread& thread, int base, int return_slot, int nargs, ClosureObject* closure) {
    if (!check_call_depth(thread)) {
        return false;
    }
    auto& call_stack = thread.call_stack;
    int& ip = thread.ip;
    Stack& stack = thread.stack;
    const RuntimeFunctionPrototype& prototype = closure->unit->function_prototypes[closure->function];
    const std::size_t arity = closure->arity;
    const int caller_top = stack.size();

    // 当前 closure 直接保存在新 FrameInfo 中，并由 Thread 作为 GC 根扫描。
    // 普通函数和 Class 方法共用 ClosureObject。
    const int caller_fp = stack.fp;
    const int frame_base = caller_fp + base;
    int next_fp = frame_base;
    int next_vararg_base = 0;
    int next_vararg_count = 0;
    int actual_fixed_count = nargs;
    if (closure->variadic) {
        actual_fixed_count = std::min(nargs, static_cast<int>(arity));
        next_vararg_count = nargs - actual_fixed_count;
        next_vararg_base = frame_base;
        if (actual_fixed_count != 0 && next_vararg_count != 0) {
            std::rotate(stack.begin() + frame_base, stack.begin() + frame_base + actual_fixed_count,
                stack.begin() + frame_base + nargs);
        }
        next_fp += next_vararg_count;
    }
    const std::size_t declared_stack_size = prototype.stack_size;
    const int frame_slots = std::max(static_cast<int>(arity), static_cast<int>(declared_stack_size));
    // Reserve the complete register window once and expose it as the frame top.
    // Arguments already contain valid Values; initialize every remaining slot
    // to null before GC can observe the enlarged top. Null payload bytes are
    // intentionally left untouched.
    const int callee_top = next_fp + frame_slots;
    stack.reserve(callee_top);
    const int initialized_arguments = std::min(actual_fixed_count, static_cast<int>(arity));
    stack.initialize_null(next_fp + initialized_arguments, callee_top);
    stack._set_top(std::max(caller_top, callee_top));
    call_stack.push_back({ip + 1, caller_fp, caller_fp + return_slot, thread.vararg_base, thread.vararg_count,
        static_cast<std::uint32_t>(nargs), closure});
    stack.fp = next_fp;
    thread.vararg_base = next_vararg_base;
    thread.vararg_count = next_vararg_count;
    ip = static_cast<int>(closure->entry);
    return true;
}

bool VM::begin_c_function_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs) {
    if (!check_call_depth(thread)) {
        return false;
    }
    ErrorSink error(thread);
    int& ip = thread.ip;
    Stack& stack = thread.stack;
    auto& call_stack = thread.call_stack;
    const int caller_fp = stack.fp;
    const int caller_ip = ip;
    const int original_stack_size = stack.size();
    const std::size_t caller_depth = call_stack.size();
    const int frame_base = caller_fp + base;
    for (std::size_t i = static_cast<std::size_t>(nargs); i < closure->arity; ++i) {
        stack.set_at(frame_base + static_cast<int>(i), Value::null());
    }
    call_stack.push_back({caller_ip + 1, caller_fp, caller_fp + return_slot, thread.vararg_base, thread.vararg_count,
        static_cast<std::uint32_t>(nargs), closure});
    stack.fp = frame_base;
    thread.vararg_base = 0;
    thread.vararg_count = 0;

    int result_count = 0;
    try {
        result_count = closure->c_function(*this);
    } catch (...) {
        unwind_calls(caller_depth);
        stack.truncate(original_stack_size);
        ip = caller_ip;
        throw;
    }

    if (!error.empty()) {
        unwind_calls(caller_depth);
        stack.truncate(original_stack_size);
        ip = caller_ip;
        return false;
    }
    if (result_count < 0 || result_count > stack.size() - stack.fp) {
        error = "ip=" + std::to_string(caller_ip) + ": C function returned an invalid result count";
        unwind_calls(caller_depth);
        stack.truncate(original_stack_size);
        ip = caller_ip;
        return false;
    }

    const int absolute_return_slot = caller_fp + return_slot;
    move_stack_values(thread, frame_base, absolute_return_slot, result_count);
    stack._set_top(absolute_return_slot + result_count);
    const FrameInfo frame = call_stack.back();
    call_stack.pop_back();
    stack.fp = frame.old_fp;
    thread.vararg_base = frame.old_vararg_base;
    thread.vararg_count = frame.old_vararg_count;
    ip = frame.ret_ip;
    return true;
}

bool VM::begin_closure_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs) {
    if (closure->is_c_function()) {
        return begin_c_function_call(thread, base, return_slot, closure, nargs);
    }
    return begin_code_call(thread, base, return_slot, nargs, closure);
}

bool VM::begin_value_call(Thread& thread, int base, int return_slot, const Value& callee, int nargs) {
    ErrorSink error(thread);
    if (callee.is_function()) {
        return begin_closure_call(thread, base, return_slot, callee.as_closure(), nargs);
    }

    if (callee.is_dynamic_object()) {
        const Value receiver = callee;
        const Value* field = dynamic_object_metamethod(receiver, MetaMethod::Call);
        if (field != nullptr) {
            const Value call_target = *field;
            if (!call_target.is_function()) {
                error = "ip=" + std::to_string(thread.ip) + ": '__call' field must be function";
                return false;
            }

            Stack& stack = thread.stack;
            for (int i = nargs; i > 0; --i) {
                stack.set_local(base + i, stack.local(base + i - 1));
            }
            stack.set_local(base, receiver);
            return begin_closure_call(thread, base, return_slot, call_target.as_closure(), nargs + 1);
        }
    }

    char buf[128];
    std::snprintf(buf, sizeof(buf), "ip=%d: call target must be function", thread.ip);
    error = buf;
    return false;
}

void VM::move_stack_values(Thread& thread, int source, int destination, int count) {
    Stack& stack = thread.stack;
    if (destination < source) {
        for (int i = 0; i < count; ++i) {
            stack.set_at(destination + i, stack.at(source + i));
        }
    } else if (destination > source) {
        for (int i = count; i > 0; --i) {
            stack.set_at(destination + i - 1, stack.at(source + i - 1));
        }
    }
}

void VM::finish_code_return(Thread& thread, int source, int count) {
    const FrameInfo frame = thread.call_stack.back();
    move_stack_values(thread, thread.stack.fp + source, frame.return_slot, count);
    thread.stack._set_top(frame.return_slot + count);

    thread.call_stack.pop_back();
    thread.stack.fp = frame.old_fp;
    thread.vararg_base = frame.old_vararg_base;
    thread.vararg_count = frame.old_vararg_count;
    thread.ip = frame.ret_ip;
}

void VM::finish_code_vararg_return(Thread& thread, int source, int fixed_count) {
    const FrameInfo frame = thread.call_stack.back();
    if (fixed_count == 0) {
        move_stack_values(thread, thread.vararg_base, frame.return_slot, thread.vararg_count);
        thread.stack._set_top(frame.return_slot + thread.vararg_count);
    } else {
        // Fixed results live above the vararg range, while the final order is
        // [fixed results, varargs]. Save fixed results in temporary stack slots
        // so rearranging either overlapping range cannot destroy the other.
        const int temporary = thread.stack.size();
        thread.stack.reserve(temporary + fixed_count);
        move_stack_values(thread, thread.stack.fp + source, temporary, fixed_count);
        move_stack_values(thread, thread.vararg_base, frame.return_slot + fixed_count, thread.vararg_count);
        move_stack_values(thread, temporary, frame.return_slot, fixed_count);
        thread.stack._set_top(frame.return_slot + fixed_count + thread.vararg_count);
    }

    thread.call_stack.pop_back();
    thread.stack.fp = frame.old_fp;
    thread.vararg_base = frame.old_vararg_base;
    thread.vararg_count = frame.old_vararg_count;
    thread.ip = frame.ret_ip;
}

void VM::unwind_calls(std::size_t call_depth) {
    while (static_cast<std::size_t>(active_thread->call_stack.size()) > call_depth) {
        const int frame_base = active_thread->stack.fp;
        const FrameInfo frame = active_thread->call_stack.back();
        // 唯一不由 CloseUpvalues 字节码触发的关闭路径：运行时错误会直接丢弃调用帧，
        // 因而必须在异常展开期间强制关闭仍指向该帧的 open upvalue。
        if (frame.closure == nullptr || frame.closure->is_bytecode()) {
            close_upvalues(static_cast<std::size_t>(frame_base));
        }
        active_thread->call_stack.pop_back();
        active_thread->stack.fp = frame.old_fp;
        active_thread->vararg_base = frame.old_vararg_base;
        active_thread->vararg_count = frame.old_vararg_count;
        active_thread->ip = frame.ret_ip;
    }
}

int VM::push_compiled_closure(CompiledUnit* unit, std::size_t function, std::uint64_t entry) {
    Stack& stack = active_thread->stack;
    Value closure = make_function(unit, function, entry);
    const int slot = stack.size();
    stack.push(closure);
    return slot;
}

bool VM::call(int function_slot, int nargs) {
    Thread& thread = *active_thread;
    auto& call_stack = active_thread->call_stack;
    ErrorSink error(*active_thread);
    int& ip = active_thread->ip;
    Stack& stack = active_thread->stack;
    if (!call_stack.empty() || active_thread->vararg_count != 0 || stack.fp != 0) {
        error = "VM is already executing a call";
        return false;
    }
    if (!error.empty()) {
        return false;
    }
    if (function_slot < 0 || function_slot >= stack.size() || nargs < 0 || nargs > stack.size() - function_slot - 1) {
        error = "invalid host call stack range";
        return false;
    }
    const int consumed_end = function_slot + nargs + 1;
    const int call_base = stack.size();
    const int caller_ip = ip;

    // 被调帧必须位于当前宿主值之后。先复制参数，既不要求调用区间在
    // 栈顶，也不会让被调函数的局部变量覆盖其后的其他 chunk/value。
    try {
        stack.reserve(stack.size() + nargs);
        for (int i = 0; i < nargs; ++i) {
            const Value argument = stack.at(function_slot + 1 + i);
            stack.push(argument);
        }

        // begin_value_call saves ip + 1 as the host return address. Execution
        // stops once the call stack is empty, without entering another chunk.
        ip = 0;
        const Value callee = stack.at(function_slot);
        if (!begin_value_call(thread, call_base, call_base, callee, nargs)) {
            stack.truncate(call_base);
            return false;
        }
        run_until(0);
        if (error.empty() && (!call_stack.empty() || thread.vararg_count != 0 || stack.fp != 0)) {
            error = "host-called function ended without returning";
        }
        if (!error.empty()) {
            unwind_calls(0);
            stack.truncate(call_base);
            return false;
        }
    } catch (...) {
        // Close captured locals before truncating their slots. A C++ exception
        // must leave the VM reusable just like a script runtime error does.
        unwind_calls(0);
        stack.truncate(call_base);
        ip = caller_ip;
        throw;
    }

    // 当前布局是 [function,args][其后的宿主值][results]。原地旋转后两段，
    // 再删除 function/args，得到 [results][其后的宿主值]，无需临时结果容器。
    std::rotate(stack.begin() + consumed_end, stack.begin() + call_base, stack.end());
    stack.erase(function_slot, consumed_end);
    return true;
}

bool VM::call_from_c_function(int function_slot, int nargs, int& result_count) {
    Thread& thread = *active_thread;
    auto& call_stack = active_thread->call_stack;
    ErrorSink error(*active_thread);
    Stack& stack = active_thread->stack;
    result_count = 0;
    ClosureObject* current_closure = thread.current_closure();
    if (current_closure == nullptr || !current_closure->is_c_function()) {
        error = "nested host call requires a running C function";
        return false;
    }
    if (function_slot < stack.fp || function_slot >= stack.size() || nargs < 0 ||
        function_slot + nargs + 1 != stack.size()) {
        error = "invalid nested call stack range";
        return false;
    }

    const std::size_t call_depth = call_stack.size();
    const int caller_ip = thread.ip;
    const Value callee = stack.at(function_slot);
    const int relative_function = function_slot - stack.fp;
    try {
        if (!begin_value_call(thread, relative_function + 1, relative_function, callee, nargs)) {
            return false;
        }
        if (static_cast<std::size_t>(call_stack.size()) > call_depth) {
            run_until(call_depth);
        }
        if (!error.empty()) {
            unwind_calls(call_depth);
            return false;
        }
        if (static_cast<std::size_t>(call_stack.size()) != call_depth) {
            error = "nested function ended without returning";
            unwind_calls(call_depth);
            return false;
        }
    } catch (...) {
        unwind_calls(call_depth);
        stack.truncate(function_slot);
        thread.ip = caller_ip;
        throw;
    }

    result_count = stack.size() - function_slot;
    return true;
}

bool VM::get_member(const Value& receiver, const Value& key, Value& result) {
    return get_member_hashed(receiver, key, ValueHash{}(key), result);
}

bool VM::get_member_hashed(const Value& receiver, const Value& key, std::size_t hash, Value& result) {
    ErrorSink error(*active_thread);
    const int caller_ip = active_thread->ip;
    const bool string_key = key.is_string();
    const StringValue name = string_key ? StringValue::from_value(key) : StringValue();

    if (receiver.is_dynamic_object()) {
        const FieldObject* object = receiver.as_dynamic_object();
        const ObjectInstance* instance = receiver.is_instance() ? receiver.as_instance() : nullptr;
        if (const Value* field = object->find_field(key, hash)) {
            result = *field;
            return true;
        }
        if (string_key && instance != nullptr && instance->find_method(name, hash) != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": member '" + host_string(name) +
                    "' is a method and must be called";
            return false;
        }
        if (const Value* getter = dynamic_object_metamethod(receiver, MetaMethod::Get)) {
            const Value arguments[] = {receiver, key};
            return invoke_metamethod(*getter, MetaMethod::Get, "member get", arguments, 2, result);
        }
        if (!object->frozen) {
            result = Value::null();
            return true;
        }
        const std::string description =
            instance == nullptr ? "object" : "object " + host_string(instance->class_value->class_name);
        error =
            string_key
                ? "ip=" + std::to_string(caller_ip) + ": " + description + " has no member '" + host_string(name) + "'"
                : "ip=" + std::to_string(caller_ip) + ": " + description + " has no field for key " + print_text(key);
        return false;
    }

    if (receiver.is_class()) {
        const ClassObject* class_value = receiver.as_class();
        if (string_key) {
            if (class_value->find_class_member(name, hash, result)) {
                return true;
            }
        } else if (const Value* field = class_value->find_field(key, hash)) {
            result = *field;
            return true;
        }
        if (!class_value->frozen) {
            result = Value::null();
            return true;
        }
        error = string_key
                    ? "ip=" + std::to_string(caller_ip) + ": class " + host_string(class_value->class_name) +
                          " has no member '" + host_string(name) + "'"
                    : "ip=" + std::to_string(caller_ip) + ": class " + host_string(class_value->class_name) +
                          " has no field for key " + print_text(key);
        return false;
    }

    ClassObject* type = type_of(receiver);
    if (string_key && type->find_method(name, hash) != nullptr) {
        error =
            "ip=" + std::to_string(caller_ip) + ": member '" + host_string(name) + "' is a method and must be called";
        return false;
    }
    error = string_key ? "ip=" + std::to_string(caller_ip) + ": " + type_name(receiver.type) + " has no member '" +
                             host_string(name) + "'"
                       : "ip=" + std::to_string(caller_ip) + ": cannot index " + type_name(receiver.type) + " with " +
                             print_text(key);
    return false;
}

bool VM::set_member(const Value& receiver, const Value& key, const Value& value) {
    ErrorSink error(*active_thread);
    const int caller_ip = active_thread->ip;
    const bool string_key = key.is_string();
    const StringValue name = string_key ? StringValue::from_value(key) : StringValue();

    if (receiver.is_dynamic_object()) {
        FieldObject* object = receiver.as_dynamic_object();
        if (object->frozen) {
            error = "ip=" + std::to_string(caller_ip) + ": cannot modify frozen object";
            return false;
        }
        ObjectInstance* instance = receiver.is_instance() ? receiver.as_instance() : nullptr;
        if (Value* field = object->find_field(key)) {
            if (const char* reason = object->weak_field_error(key, value)) {
                error = "ip=" + std::to_string(caller_ip) + ": " + reason;
                return false;
            }
            *field = value;
            return true;
        }
        if (string_key && instance != nullptr && instance->find_method(name) != nullptr) {
            if (const char* reason = object->weak_field_error(key, value)) {
                error = "ip=" + std::to_string(caller_ip) + ": " + reason;
                return false;
            }
            object->set_field(key, value);
            return true;
        }

        if (const Value* setter = dynamic_object_metamethod(receiver, MetaMethod::Set)) {
            Value ignored = Value::null();
            const Value arguments[] = {receiver, key, value};
            return invoke_metamethod(*setter, MetaMethod::Set, "member set", arguments, 3, ignored);
        }

        if (const char* reason = object->weak_field_error(key, value)) {
            error = "ip=" + std::to_string(caller_ip) + ": " + reason;
            return false;
        }
        object->set_field(key, value);
        return true;
    }

    if (receiver.is_class()) {
        if (receiver.as_class()->frozen) {
            error = "ip=" + std::to_string(caller_ip) + ": cannot modify frozen object";
            return false;
        }
        if (const char* reason = receiver.as_class()->weak_field_error(key, value)) {
            error = "ip=" + std::to_string(caller_ip) + ": " + reason;
            return false;
        }
        receiver.as_class()->set_field(key, value);
        return true;
    }

    error = string_key
                ? "ip=" + std::to_string(caller_ip) + ": cannot assign member '" + host_string(name) + "' on " +
                      type_name(receiver.type)
                : "ip=" + std::to_string(caller_ip) + ": cannot assign indexed field on " + type_name(receiver.type);
    return false;
}

bool VM::resolve_member_call(const Value& receiver, const StringValue& name, Value& callable, bool& pass_receiver) {
    return resolve_member_call_hashed(receiver, name, ValueHash{}(name.as_value()), callable, pass_receiver);
}

bool VM::resolve_member_call_hashed(const Value& receiver, const StringValue& name, std::size_t hash, Value& callable,
    bool& pass_receiver) {
    pass_receiver = false;
    ClosureObject* method = nullptr;
    if (receiver.is_instance()) {
        method = receiver.as_instance()->find_method(name, hash);
    } else if (!receiver.is_plain_object() && !receiver.is_class()) {
        method = type_of(receiver)->find_method(name, hash);
    }

    // The declared method slot determines receiver injection, even when an
    // instance field overrides it. Ordinary callback fields receive no self.
    if (method != nullptr) {
        const Value* field = receiver.is_instance() ? receiver.as_instance()->find_field(name.as_value(), hash) : nullptr;
        callable = field == nullptr ? Value::from_function(method) : *field;
        pass_receiver = true;
    } else if (!get_member_hashed(receiver, name.as_value(), hash, callable)) {
        return false;
    }

    // Callable objects follow the ordinary __call protocol. Its function-type
    // check and insertion of the callable object's own receiver happen in
    // begin_value_call, just as for a direct function call.
    if (callable.is_function() || dynamic_object_metamethod(callable, MetaMethod::Call) != nullptr) {
        return true;
    }
    ErrorSink error(*active_thread);
    error = "ip=" + std::to_string(active_thread->ip) + ": member '" + host_string(name) + "' is not callable";
    return false;
}

bool VM::prepare_iterator(const Value& iterable, Value& iterator, Value& callable) {
    ErrorSink error(*active_thread);
    const int caller_ip = active_thread->ip;
    iterator = iterable;
    callable = Value::null();
    bool used_factory = false;

    if (iterator.is_dynamic_object()) {
        const Value* iter_field = dynamic_object_metamethod(iterator, MetaMethod::Iter);
        if (iter_field != nullptr) {
            const Value factory = *iter_field;
            const Value source = iterator;
            if (!invoke_metamethod(factory, MetaMethod::Iter, "iterator factory", &source, 1, iterator)) {
                return false;
            }
            used_factory = true;
        }
    }

    if (iterator.is_function()) {
        callable = iterator;
        return true;
    }
    if (iterator.is_dynamic_object()) {
        const Value* call_field = dynamic_object_metamethod(iterator, MetaMethod::Call);
        if (call_field == nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": iterator object has no '__call' field";
            return false;
        }
        if (!call_field->is_function()) {
            error = "ip=" + std::to_string(caller_ip) + ": iterator '__call' field must be function";
            return false;
        }
        callable = *call_field;
        return true;
    }

    error = "ip=" + std::to_string(caller_ip) +
            (used_factory ? ": iterator '__iter' must return function or callable object"
                          : ": iterator must be function or callable object");
    return false;
}

bool VM::invoke_metamethod(const Value& callable, MetaMethod metamethod, std::string_view operation_kind,
    const Value* arguments, int argument_count, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;

    if (!callable.is_function()) {
        error = "ip=" + std::to_string(caller_ip) + ": '" + metamethod_name(metamethod) + "' field must be function";
        return false;
    }

    Stack& stack = thread.stack;
    const int saved_top = stack.size();
    const int call_slot = saved_top;
    const std::size_t call_depth = thread.call_stack.size();
    try {
        stack.reserve(stack.size() + argument_count + 1);
        stack.push(callable);
        for (int index = 0; index < argument_count; ++index) {
            stack.push(arguments[index]);
        }
        const int relative_function = call_slot - stack.fp;
        if (!begin_value_call(thread, relative_function + 1, relative_function, callable, argument_count)) {
            stack._set_top(saved_top);
            thread.ip = caller_ip;
            return false;
        }
        if (static_cast<std::size_t>(thread.call_stack.size()) > call_depth) {
            run_until(call_depth);
        }
        if (error.empty() && thread.state == ThreadState::Suspended) {
            error = "ip=" + std::to_string(caller_ip) + ": " + std::string(operation_kind) + " metamethod cannot yield";
            thread.set_state(ThreadState::Running);
        }
        if (!error.empty()) {
            unwind_calls(call_depth);
            stack._set_top(saved_top);
            thread.ip = caller_ip;
            return false;
        }
        if (static_cast<std::size_t>(thread.call_stack.size()) != call_depth) {
            error = "ip=" + std::to_string(caller_ip) + ": " + std::string(operation_kind) +
                    " metamethod ended without returning";
            unwind_calls(call_depth);
            stack._set_top(saved_top);
            thread.ip = caller_ip;
            return false;
        }

        const int result_count = stack.size() - call_slot;
        result = result_count == 0 ? Value::null() : stack._at(call_slot);
    } catch (...) {
        unwind_calls(call_depth);
        stack.truncate(saved_top);
        thread.ip = caller_ip;
        throw;
    }
    stack._set_top(saved_top);
    thread.ip = caller_ip;
    return true;
}

bool VM::invoke_binary_metamethod(MetaMethod metamethod, std::string_view operation_kind, const Value& lhs,
    const Value& rhs, Value& result, bool& found) {
    const Value* callable = dynamic_object_metamethod(lhs, metamethod);
    if (callable == nullptr) {
        callable = dynamic_object_metamethod(rhs, metamethod);
    }
    if (callable == nullptr) {
        found = false;
        return true;
    }

    found = true;
    const Value callable_value = *callable;
    const Value arguments[] = {lhs, rhs};
    return invoke_metamethod(callable_value, metamethod, operation_kind, arguments, 2, result);
}

bool VM::invoke_unary_metamethod(MetaMethod metamethod, std::string_view operation_kind, const Value& operand,
    Value& result, bool& found) {
    const Value* callable = dynamic_object_metamethod(operand, metamethod);
    if (callable == nullptr) {
        found = false;
        return true;
    }

    found = true;
    const Value callable_value = *callable;
    const Value arguments[] = {operand};
    return invoke_metamethod(callable_value, metamethod, operation_kind, arguments, 1, result);
}

template <Op operation, auto IntegerOperation, auto FloatingOperation>
bool VM::arithmetic_impl(const Value& lhs, const Value& rhs, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;
    const Value left = lhs;
    const Value right = rhs;

    if (both_number_types(left.type, right.type)) {
        const char* arithmetic_error = nullptr;
        result = _arith_eval<IntegerOperation, FloatingOperation>(left, right, arithmetic_error);
        if (arithmetic_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + arithmetic_error;
            return false;
        }
        return true;
    }

    MetaMethod metamethod = MetaMethod::Add;
    if constexpr (operation == Op::Add) {
        metamethod = MetaMethod::Add;
    } else if constexpr (operation == Op::Sub) {
        metamethod = MetaMethod::Subtract;
    } else if constexpr (operation == Op::Mul) {
        metamethod = MetaMethod::Multiply;
    } else if constexpr (operation == Op::Div) {
        metamethod = MetaMethod::Divide;
    } else if constexpr (operation == Op::IDiv) {
        metamethod = MetaMethod::IntegerDivide;
    } else if constexpr (operation == Op::Mod) {
        metamethod = MetaMethod::Modulo;
    }

    if (!left.is_dynamic_object() && !right.is_dynamic_object()) {
        error = "ip=" + std::to_string(caller_ip) + ": arithmetic operand must be int or float";
        return false;
    }

    bool found = false;
    if (!invoke_binary_metamethod(metamethod, "arithmetic", left, right, result, found)) {
        return false;
    }
    if (!found) {
        error = "ip=" + std::to_string(caller_ip) + ": arithmetic operand must be int or float";
        return false;
    }
    return true;
}

bool VM::arithmetic(Op op, const Value& lhs, const Value& rhs, Value& result) {
    switch (op) {
        case Op::Add:
            return arithmetic_impl<Op::Add, arithmetic_add<std::int64_t>, arithmetic_add<double>>(lhs, rhs, result);
        case Op::Sub:
            return arithmetic_impl<Op::Sub, arithmetic_subtract<std::int64_t>, arithmetic_subtract<double>>(lhs, rhs,
                result);
        case Op::Mul:
            return arithmetic_impl<Op::Mul, arithmetic_multiply<std::int64_t>, arithmetic_multiply<double>>(lhs, rhs,
                result);
        case Op::Div:
            return arithmetic_impl<Op::Div, arithmetic_divide<std::int64_t>, arithmetic_divide<double>>(lhs, rhs,
                result);
        case Op::IDiv:
            return arithmetic_impl<Op::IDiv, arithmetic_floor_divide<std::int64_t>, arithmetic_floor_divide<double>>(
                lhs, rhs, result);
        case Op::Mod:
            return arithmetic_impl<Op::Mod, arithmetic_modulo<std::int64_t>, arithmetic_modulo<double>>(lhs, rhs,
                result);
        default:
            active_thread->set_error("ip=" + std::to_string(active_thread->ip) + ": unknown arithmetic operator");
            return false;
    }
}

template <Op operation, auto IntegerOperation, auto FloatingOperation>
bool VM::execute_arithmetic_instruction(Stack& stack, int& ip, Instruction instruction) {
    const int a = GET_A(instruction);
    const int b = GET_B(instruction);
    const int c = GET_C(instruction);
    const Value left = stack._local(b);
    const Value right = GET_K(instruction) ? Value(static_cast<std::int64_t>(c)) : stack._local(c);
    if (GET_K(instruction) && left.is_int()) {
        const char* operation_error = nullptr;
        const Value fast_result = IntegerOperation(left.as_int(), static_cast<std::int64_t>(c), operation_error);
        if (operation_error == nullptr) {
            stack._set_local(a, fast_result);
            ++ip;
            return true;
        }
    }
    Value result = Value::null();
    if (!arithmetic_impl<operation, IntegerOperation, FloatingOperation>(left, right, result)) {
        return false;
    }
    stack._set_local(a, result);
    ++ip;
    return true;
}

template <Op operation> bool VM::bitwise_impl(const Value& lhs, const Value& rhs, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;
    const Value left = lhs;
    const Value right = rhs;

    if (left.is_int() && right.is_int()) {
        const char* bitwise_error = nullptr;
        result = _bit_eval<operation>(left, right, bitwise_error);
        if (bitwise_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + bitwise_error;
            return false;
        }
        return true;
    }

    MetaMethod metamethod = MetaMethod::BitAnd;
    if constexpr (operation == Op::BitAnd) {
        metamethod = MetaMethod::BitAnd;
    } else if constexpr (operation == Op::BitOr) {
        metamethod = MetaMethod::BitOr;
    } else if constexpr (operation == Op::BitXor) {
        metamethod = MetaMethod::BitXor;
    } else if constexpr (operation == Op::Shl) {
        metamethod = MetaMethod::ShiftLeft;
    } else if constexpr (operation == Op::Shr) {
        metamethod = MetaMethod::ShiftRight;
    }

    if (!left.is_dynamic_object() && !right.is_dynamic_object()) {
        error = "ip=" + std::to_string(caller_ip) + ": bitwise operand must be int";
        return false;
    }

    bool found = false;
    if (!invoke_binary_metamethod(metamethod, "bitwise", left, right, result, found)) {
        return false;
    }
    if (!found) {
        error = "ip=" + std::to_string(caller_ip) + ": bitwise operand must be int";
        return false;
    }
    return true;
}

bool VM::bitwise(Op op, const Value& lhs, const Value& rhs, Value& result) {
    switch (op) {
        case Op::BitAnd:
            return bitwise_impl<Op::BitAnd>(lhs, rhs, result);
        case Op::BitOr:
            return bitwise_impl<Op::BitOr>(lhs, rhs, result);
        case Op::BitXor:
            return bitwise_impl<Op::BitXor>(lhs, rhs, result);
        case Op::Shl:
            return bitwise_impl<Op::Shl>(lhs, rhs, result);
        case Op::Shr:
            return bitwise_impl<Op::Shr>(lhs, rhs, result);
        default:
            active_thread->set_error("ip=" + std::to_string(active_thread->ip) + ": unknown bitwise operator");
            return false;
    }
}

template <Op operation> bool VM::execute_bitwise_instruction(Stack& stack, int& ip, Instruction instruction) {
    const int a = GET_A(instruction);
    const Value left = stack._local(GET_B(instruction));
    const Value right = GET_K(instruction) ? Value(static_cast<std::int64_t>(GET_C(instruction)))
                                           : stack._local(GET_C(instruction));
    Value result = Value::null();
    if (!bitwise_impl<operation>(left, right, result)) {
        return false;
    }
    stack._set_local(a, result);
    ++ip;
    return true;
}

template <Op operation> bool VM::unary_impl(const Value& operand, Value& result) {
    static_assert(operation == Op::Positive || operation == Op::Negative || operation == Op::BitNot,
        "logical not has a specialized implementation");

    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;
    const Value value = operand;

    bool use_builtin;
    if constexpr (operation == Op::Positive || operation == Op::Negative) {
        use_builtin = is_number_type(value.type);
    } else {
        use_builtin = value.is_int();
    }
    if (use_builtin) {
        const char* unary_error = nullptr;
        result = _unary_eval<operation>(value, unary_error);
        if (unary_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + unary_error;
            return false;
        }
        return true;
    }

    MetaMethod metamethod = MetaMethod::Positive;
    const char* unsupported_error = nullptr;
    if constexpr (operation == Op::Positive) {
        metamethod = MetaMethod::Positive;
        unsupported_error = "unary + operand must be int or float";
    } else if constexpr (operation == Op::Negative) {
        metamethod = MetaMethod::Negative;
        unsupported_error = "unary - operand must be int or float";
    } else {
        metamethod = MetaMethod::BitNot;
        unsupported_error = "unary ~ operand must be int";
    }

    if (!value.is_dynamic_object()) {
        error = "ip=" + std::to_string(caller_ip) + ": " + unsupported_error;
        return false;
    }

    bool found = false;
    if (!invoke_unary_metamethod(metamethod, "unary", value, result, found)) {
        return false;
    }
    if (!found) {
        error = "ip=" + std::to_string(caller_ip) + ": " + unsupported_error;
        return false;
    }
    return true;
}

template <> bool VM::unary_impl<Op::Not>(const Value& operand, Value& result) {
    if (operand.is_dynamic_object()) {
        bool found = false;
        if (!invoke_unary_metamethod(MetaMethod::Not, "unary", operand, result, found)) {
            return false;
        }
        if (found) {
            bool negated = false;
            if (!to_bool(result, negated)) {
                return false;
            }
            result = Value(negated);
            return true;
        }
    }

    bool boolean = false;
    if (!to_bool(operand, boolean)) {
        return false;
    }
    result = Value(!boolean);
    return true;
}

bool VM::to_bool(const Value& input, bool& result) {
    const Value value = input;
    const Value* method = dynamic_object_metamethod(value, MetaMethod::Bool);
    if (value.is_class()) {
        method = value.as_class()->find_metamethod(MetaMethod::Bool);
    }
    if (method != nullptr) {
        const Value callable = *method;
        Value converted = Value::null();
        if (!invoke_metamethod(callable, MetaMethod::Bool, "boolean conversion", &value, 1, converted)) {
            return false;
        }
        if (!converted.is_bool()) {
            active_thread->set_error("ip=" + std::to_string(active_thread->ip) + ": '__bool' must return bool");
            return false;
        }
        result = converted.as_bool();
        return true;
    }

    const char* conversion_error = nullptr;
    const Value converted = bool_eval(value, conversion_error);
    if (conversion_error != nullptr) {
        active_thread->set_error("ip=" + std::to_string(active_thread->ip) + ": " + conversion_error);
        return false;
    }
    result = converted.as_bool();
    return true;
}

bool VM::unary(Op op, const Value& operand, Value& result) {
    switch (op) {
        case Op::Positive:
            return unary_impl<Op::Positive>(operand, result);
        case Op::Negative:
            return unary_impl<Op::Negative>(operand, result);
        case Op::BitNot:
            return unary_impl<Op::BitNot>(operand, result);
        case Op::Not:
            return unary_impl<Op::Not>(operand, result);
        default:
            active_thread->set_error("ip=" + std::to_string(active_thread->ip) + ": unknown unary operator");
            return false;
    }
}

template <Op operation> bool VM::execute_unary_instruction(Stack& stack, int& ip, Instruction instruction) {
    const int a = GET_A(instruction);
    const Value operand = stack._local(GET_B(instruction));
    Value result = Value::null();
    if (!unary_impl<operation>(operand, result)) {
        return false;
    }
    stack._set_local(a, result);
    ++ip;
    return true;
}

bool VM::compare_order(const Value& lhs, const Value& rhs, ComparisonOrder& order) {
    if (both_number_types(lhs.type, rhs.type)) {
        order = compare_numeric(lhs, rhs);
        return true;
    }
    if (lhs.is_string() && rhs.is_string()) {
        const std::string_view left = lhs.as_string_view();
        const std::string_view right = rhs.as_string_view();
        order = left < right ? ComparisonOrder::Less
                            : left > right ? ComparisonOrder::Greater : ComparisonOrder::Equal;
        return true;
    }

    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;
    Value metamethod_result = Value::null();
    bool found = false;
    if (!invoke_binary_metamethod(MetaMethod::Compare, "comparison", lhs, rhs, metamethod_result, found)) {
        return false;
    }
    if (found) {
        if (!metamethod_result.is_int()) {
            error = "ip=" + std::to_string(caller_ip) + ": '__cmp' must return int";
            return false;
        }
        const std::int64_t comparison = metamethod_result.as_int();
        order = comparison < 0 ? ComparisonOrder::Less
                              : comparison > 0 ? ComparisonOrder::Greater : ComparisonOrder::Equal;
        return true;
    }

    error = "ip=" + std::to_string(caller_ip) + ": comparison operands must both be numeric or string";
    return false;
}

template <Op operation> bool VM::compare_impl(const Value& lhs, const Value& rhs, Value& result) {
    constexpr bool equality = operation == Op::Eq || operation == Op::Ne;
    if constexpr (equality) {
        if (!lhs.is_dynamic_object() && !rhs.is_dynamic_object()) {
            result = _cmp_eval<operation>(lhs, rhs);
            return true;
        }

        Value metamethod_result = Value::null();
        bool found = false;
        if (!invoke_binary_metamethod(MetaMethod::Equal, "comparison", lhs, rhs, metamethod_result, found)) {
            return false;
        }
        if (found) {
            bool converted = false;
            if (!to_bool(metamethod_result, converted)) {
                return false;
            }
            result = Value(operation == Op::Ne ? !converted : converted);
            return true;
        }
        result = _cmp_eval<operation>(lhs, rhs);
        return true;
    } else {
        if (!lhs.is_dynamic_object() && !rhs.is_dynamic_object() &&
            (both_number_types(lhs.type, rhs.type) || (lhs.is_string() && rhs.is_string()))) {
            result = _cmp_eval<operation>(lhs, rhs);
            return true;
        }

        ComparisonOrder order;
        if (!compare_order(lhs, rhs, order)) {
            return false;
        }
        if constexpr (operation == Op::Lt) {
            result = Value(order == ComparisonOrder::Less);
        } else if constexpr (operation == Op::Le) {
            result = Value(order == ComparisonOrder::Less || order == ComparisonOrder::Equal);
        } else if constexpr (operation == Op::Gt) {
            result = Value(order == ComparisonOrder::Greater);
        } else {
            result = Value(order == ComparisonOrder::Greater || order == ComparisonOrder::Equal);
        }
        return true;
    }
}

bool VM::compare(Op op, const Value& lhs, const Value& rhs, Value& result) {
    switch (op) {
        case Op::Eq:
            return compare_impl<Op::Eq>(lhs, rhs, result);
        case Op::Ne:
            return compare_impl<Op::Ne>(lhs, rhs, result);
        case Op::Lt:
            return compare_impl<Op::Lt>(lhs, rhs, result);
        case Op::Le:
            return compare_impl<Op::Le>(lhs, rhs, result);
        case Op::Gt:
            return compare_impl<Op::Gt>(lhs, rhs, result);
        case Op::Ge:
            return compare_impl<Op::Ge>(lhs, rhs, result);
        default:
            active_thread->set_error("ip=" + std::to_string(active_thread->ip) + ": unknown comparison operator");
            return false;
    }
}

template <Op operation> bool VM::execute_comparison_instruction(Stack& stack, int& ip, Instruction instruction) {
    const int a = GET_A(instruction);
    const Value left = stack._local(GET_B(instruction));
    const Value right = GET_K(instruction) ? Value(static_cast<std::int64_t>(GET_C(instruction)))
                                           : stack._local(GET_C(instruction));
    Value result = Value::null();
    if (!compare_impl<operation>(left, right, result)) {
        return false;
    }
    stack._set_local(a, result);
    ++ip;
    return true;
}

bool VM::run(Thread* thread, int& result_count) {
    result_count = 0;
    if (thread == nullptr || thread->owner != this || thread == active_thread ||
        (thread->state != ThreadState::Ready && thread->state != ThreadState::Suspended) ||
        (thread->state == ThreadState::Ready && thread->closure == nullptr)) {
        return false;
    }

    const bool starting = thread->state == ThreadState::Ready;
    Thread* caller = active_thread;
    auto caller_root = gc.root(caller);
    auto thread_root = gc.root(thread);
    const int caller_stack_size = caller->stack.size();
    thread->set_state(ThreadState::Running);
    thread->yield_source = 0;
    thread->yield_fixed_count = 0;
    thread->yield_varargs = false;
    active_thread = thread;
    bool succeeded = false;
    try {
        if (starting) {
            const int nargs = thread->stack.size();
            ClosureObject* entry = thread->closure;
            if (begin_closure_call(*thread, 0, 0, entry, nargs) && entry->is_bytecode()) {
                run_until(0);
            }
        } else {
            run_until(0);
        }

        if (!thread->error.empty()) {
            unwind_calls(0);
            close_upvalues(*thread, 0);
            thread->set_state(ThreadState::Dead);
            thread->closure = nullptr;
            thread->stack.truncate(0);
        } else if (thread->state == ThreadState::Suspended) {
            result_count = thread->yield_fixed_count;
            if (thread->yield_varargs) {
                result_count += thread->vararg_count;
            }
            succeeded = true;
        } else if (thread->call_stack.empty() && thread->vararg_count == 0 && thread->stack.fp == 0) {
            thread->set_state(ThreadState::Dead);
            thread->closure = nullptr;
            result_count = thread->stack.size();
            succeeded = true;
        } else {
            thread->set_error("thread entry ended without returning");
            unwind_calls(0);
            close_upvalues(*thread, 0);
            thread->set_state(ThreadState::Dead);
            thread->closure = nullptr;
            thread->stack.truncate(0);
        }
        thread->result_count = result_count;
        active_thread = caller;
    } catch (...) {
        unwind_calls(0);
        close_upvalues(*thread, 0);
        thread->set_state(ThreadState::Dead);
        thread->closure = nullptr;
        thread->stack.truncate(0);
        caller->stack.truncate(caller_stack_size);
        active_thread = caller;
        throw;
    }

    try {
        if (succeeded) {
            caller->stack.reserve(caller->stack.size() + result_count);
            if (thread->state == ThreadState::Suspended) {
                for (int i = 0; i < thread->yield_fixed_count; ++i) {
                    caller->stack.push(thread->stack.at(thread->yield_source + i));
                }
                if (thread->yield_varargs) {
                    for (int i = 0; i < thread->vararg_count; ++i) {
                        caller->stack.push(thread->stack.at(thread->vararg_base + i));
                    }
                }
            } else {
                for (const Value& result : thread->stack) {
                    caller->stack.push(result);
                }
            }
        }
    } catch (...) {
        caller->stack.truncate(caller_stack_size);
        if (thread->state == ThreadState::Dead) {
            thread->stack.truncate(0);
        }
        throw;
    }
    if (thread->state == ThreadState::Dead) {
        thread->stack.truncate(0);
    }
    return succeeded;
}

void VM::run_until(std::size_t call_depth) {
    // Only valid CompiledUnit bytecode reaches this loop. Pool indices,
    // register operands, instruction pairing, and return structure are trusted;
    // checks remain at host API and CFunction boundaries instead.
    Thread& thread = *active_thread;
    const ExecutionScope execution(thread);
    auto& call_stack = active_thread->call_stack;
    ErrorSink error(*active_thread);
    int& ip = active_thread->ip;
    Stack& stack = active_thread->stack;
    int& vararg_base = active_thread->vararg_base;
    int& vararg_count = active_thread->vararg_count;
    if (static_cast<std::size_t>(call_stack.size()) <= call_depth) {
        return;
    }
    ClosureObject* current = active_thread->current_closure();
    assert(current != nullptr && current->is_bytecode());
    CompiledUnit* active_unit = current->unit;
    std::size_t active_function_index = current->function;
    const RuntimeFunctionPrototype* active_prototype = &active_unit->function_prototypes[active_function_index];
    stack.reserve(stack.fp + static_cast<int>(active_prototype->stack_size));
    stack._set_top(stack.fp + static_cast<int>(active_prototype->stack_size));
    const auto refresh_active_function = [&]() {
        ClosureObject* closure = active_thread->current_closure();
        if (closure == nullptr || !closure->is_bytecode()) {
            active_unit = nullptr;
            active_prototype = nullptr;
            return;
        }
        CompiledUnit* unit = closure->unit;
        const std::size_t function = closure->function;
        if (unit == active_unit && function == active_function_index) {
            return;
        }
        active_unit = unit;
        active_function_index = function;
        active_prototype = &active_unit->function_prototypes[active_function_index];
    };
    while (true) {
        if (static_cast<std::size_t>(call_stack.size()) <= call_depth) {
            return;
        }
        if (thread.debug_hook != nullptr) {
            thread.debug_hook(*this, thread, thread.debug_hook_context);
        }
        const RuntimeFunctionPrototype& active_function = *active_prototype;
        const auto constant = [&](std::size_t index) -> Value {
            const RuntimeStringLiteral* text = active_function.constant_strings[index];
            if (text == nullptr) {
                return active_function.constants[index];
            }
            Object*& promoted = active_function.promoted_strings[index];
            if (promoted == nullptr) {
                Value created = make_string(text->view());
                if (created.is_short_string()) {
                    return created;
                }
                promoted = created.as_object();
                return created;
            }
            return Value::from_string(static_cast<StringObject*>(promoted));
        };
        const RuntimeClassPrototype* classes = active_unit->class_prototypes;
        Instruction ins = active_function.code[static_cast<std::size_t>(ip)];
        switch (GET_OP(ins)) {
            case Op::Move: {
                int a = GET_A(ins);
                int b = GET_B(ins);
                stack._set_local(a, stack._local(b));
                ++ip;
                break;
            }

            case Op::LoadConst: {
                int a = GET_A(ins);
                int bx = GET_Bx(ins);
                stack._set_local(a, constant(bx));
                ++ip;
                break;
            }

            case Op::LoadInt: {
                const int destination = GET_A(ins);
                stack._set_local_int(destination, static_cast<std::int64_t>(GET_Bx(ins)));
                ++ip;
                break;
            }

            case Op::AddI: {
                const int destination = GET_A(ins);
                const Value& source = stack._local(GET_B(ins));
                const std::int64_t immediate = GET_C(ins);
                if (source.is_int()) {
                    stack._set_local_int(destination, source.as_int() + immediate);
                } else {
                    Value result = Value::null();
                    if (!arithmetic_impl<Op::Add, arithmetic_add<std::int64_t>, arithmetic_add<double>>(source,
                            Value(immediate), result)) {
                        return;
                    }
                    stack._set_local(destination, result);
                }
                ++ip;
                break;
            }

            case Op::ModI: {
                const int destination = GET_A(ins);
                const Value& source = stack._local(GET_B(ins));
                const std::int64_t immediate = GET_C(ins);
                if (source.is_int() && immediate != 0) {
                    const std::int64_t remainder = source.as_int() % immediate;
                    stack._set_local_int(destination, remainder < 0 ? remainder + immediate : remainder);
                } else {
                    Value result = Value::null();
                    if (!arithmetic_impl<Op::Mod, arithmetic_modulo<std::int64_t>, arithmetic_modulo<double>>(source,
                            Value(immediate), result)) {
                        return;
                    }
                    stack._set_local(destination, result);
                }
                ++ip;
                break;
            }

            case Op::AddInt: {
                const Value& left = stack._local(GET_B(ins));
                const Value& right = stack._local(GET_C(ins));
                if (left.is_int() && right.is_int()) {
                    stack._set_local_int(GET_A(ins), left.as_int() + right.as_int());
                } else {
                    Value result = Value::null();
                    if (!arithmetic_impl<Op::Add, arithmetic_add<std::int64_t>, arithmetic_add<double>>(left, right,
                            result)) {
                        return;
                    }
                    stack._set_local(GET_A(ins), result);
                }
                ++ip;
                break;
            }

            case Op::SubInt: {
                const Value& left = stack._local(GET_B(ins));
                const Value& right = stack._local(GET_C(ins));
                if (left.is_int() && right.is_int()) {
                    stack._set_local_int(GET_A(ins), left.as_int() - right.as_int());
                } else {
                    Value result = Value::null();
                    if (!arithmetic_impl<Op::Sub, arithmetic_subtract<std::int64_t>, arithmetic_subtract<double>>(left,
                            right, result)) {
                        return;
                    }
                    stack._set_local(GET_A(ins), result);
                }
                ++ip;
                break;
            }

            case Op::Add:
                if (!execute_arithmetic_instruction<Op::Add, arithmetic_add<std::int64_t>, arithmetic_add<double>>(
                        stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Sub:
                if (!execute_arithmetic_instruction<Op::Sub, arithmetic_subtract<std::int64_t>,
                        arithmetic_subtract<double>>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Mul:
                if (!execute_arithmetic_instruction<Op::Mul, arithmetic_multiply<std::int64_t>,
                        arithmetic_multiply<double>>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Div:
                if (!execute_arithmetic_instruction<Op::Div, arithmetic_divide<std::int64_t>,
                        arithmetic_divide<double>>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::IDiv:
                if (!execute_arithmetic_instruction<Op::IDiv, arithmetic_floor_divide<std::int64_t>,
                        arithmetic_floor_divide<double>>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Mod:
                if (!execute_arithmetic_instruction<Op::Mod, arithmetic_modulo<std::int64_t>,
                        arithmetic_modulo<double>>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::BitAnd:
                if (!execute_bitwise_instruction<Op::BitAnd>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::BitOr:
                if (!execute_bitwise_instruction<Op::BitOr>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::BitXor:
                if (!execute_bitwise_instruction<Op::BitXor>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Shl:
                if (!execute_bitwise_instruction<Op::Shl>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Shr:
                if (!execute_bitwise_instruction<Op::Shr>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Positive:
                if (!execute_unary_instruction<Op::Positive>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Negative:
                if (!execute_unary_instruction<Op::Negative>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::BitNot:
                if (!execute_unary_instruction<Op::BitNot>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Not:
                if (!execute_unary_instruction<Op::Not>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::GetMember:
            case Op::GetMemberConst: {
                const Op member_op = GET_OP(ins);
                const int destination = GET_A(ins);
                const Value receiver = stack._local(member_op == Op::GetMemberConst ? destination : GET_B(ins));
                const Value key = member_op == Op::GetMemberConst ? constant(static_cast<std::size_t>(GET_Bx(ins)))
                                                                  : stack._local(GET_C(ins));
                const std::size_t key_hash = member_op == Op::GetMemberConst
                                                 ? active_function.constant_hashes[GET_Bx(ins)]
                                                 : ValueHash{}(key);
                if (member_op == Op::GetMemberConst && !key.is_string()) {
                    error = "ip=" + std::to_string(ip) + ": member name must be string";
                    return;
                }
                Value result = Value::null();
                if (!get_member_hashed(receiver, key, key_hash, result)) {
                    return;
                }
                stack._set_local(destination, result);
                ++ip;
                break;
            }

            case Op::SetMember: {
                const int receiver_index = GET_A(ins);
                const int source_index = GET_B(ins);
                const Value key = stack._local(GET_C(ins));
                const Value receiver = stack._local(receiver_index);
                if (!set_member(receiver, key, stack._local(source_index))) {
                    return;
                }
                ++ip;
                break;
            }

            case Op::SetField: {
                const int receiver_index = GET_A(ins);
                const int source_index = GET_B(ins);
                const int key_index = GET_C(ins);
                const Value receiver = stack._local(receiver_index);
                if (!receiver.is_dynamic_object()) {
                    error = "ip=" + std::to_string(ip) + ": field initialization target must be object";
                    return;
                }
                FieldObject* target = receiver.as_dynamic_object();
                if (target->frozen) {
                    error = "ip=" + std::to_string(ip) + ": cannot modify frozen object";
                    return;
                }
                if (const char* reason = target->weak_field_error(stack._local(key_index), stack._local(source_index))) {
                    error = "ip=" + std::to_string(ip) + ": " + reason;
                    return;
                }
                target->set_field(stack._local(key_index), stack._local(source_index));
                ++ip;
                break;
            }

            case Op::CallMember:
            case Op::CallMemberVararg: {
                const Op call_op = GET_OP(ins);
                const bool expands_varargs = call_op == Op::CallMemberVararg;
                const int base = GET_A(ins);
                const Value name_value = GET_K(ins) ? constant(static_cast<std::size_t>(GET_B(ins)))
                                                     : stack._local(GET_B(ins));
                if (!name_value.is_string()) {
                    error = "ip=" + std::to_string(ip) + ": member name must be string";
                    return;
                }
                const StringValue name = StringValue::from_value(name_value);
                const std::size_t name_hash =
                    GET_K(ins) ? active_function.constant_hashes[GET_B(ins)] : ValueHash{}(name_value);
                std::size_t explicit_count = static_cast<std::size_t>(GET_C(ins));
                if (expands_varargs) {
                    if (static_cast<std::size_t>(vararg_count) > MASK_C - explicit_count) {
                        error = "ip=" + std::to_string(ip) + ": too many expanded member arguments";
                        return;
                    }
                    const int expanded_top = stack.fp + base + 1 + static_cast<int>(explicit_count) + vararg_count;
                    stack.reserve(expanded_top);
                    if (expanded_top > stack.size()) {
                        stack._set_top(expanded_top);
                    }
                    for (int i = 0; i < vararg_count; ++i) {
                        stack._set_local(base + 1 + static_cast<int>(explicit_count) + i, stack._at(vararg_base + i));
                    }
                    explicit_count += static_cast<std::size_t>(vararg_count);
                }

                // base holds receiver/results; explicit arguments start at base+1.
                const Value receiver = stack._local(base);
                Value callee = Value::null();
                bool pass_receiver = false;
                if (!resolve_member_call_hashed(receiver, name, name_hash, callee, pass_receiver)) {
                    return;
                }
                const int argument_base = pass_receiver ? base : base + 1;
                const int argument_count = static_cast<int>(explicit_count) + (pass_receiver ? 1 : 0);
                if (!begin_value_call(thread, argument_base, base, callee, argument_count)) {
                    return;
                }
                refresh_active_function();
                break;
            }

            case Op::CallMemberResults: {
                const int result = GET_A(ins);
                const int receiver_slot = result + 1;
                const int explicit_count = stack.size() - (stack.fp + receiver_slot + 1);
                if (explicit_count > static_cast<int>(MASK_C)) {
                    error = "ip=" + std::to_string(ip) + ": too many expanded member arguments";
                    return;
                }
                const int name_index = GET_Bx(ins);
                const StringValue name = StringValue::from_value(constant(static_cast<std::size_t>(name_index)));
                const Value receiver = stack._local(receiver_slot);
                Value callee = Value::null();
                bool pass_receiver = false;
                if (!resolve_member_call_hashed(
                        receiver, name, active_function.constant_hashes[name_index], callee, pass_receiver)) {
                    return;
                }
                const int argument_base = pass_receiver ? receiver_slot : receiver_slot + 1;
                const int argument_count = explicit_count + (pass_receiver ? 1 : 0);
                if (!begin_value_call(thread, argument_base, result, callee, argument_count)) {
                    return;
                }
                refresh_active_function();
                break;
            }

            case Op::Eq:
                if (!execute_comparison_instruction<Op::Eq>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Ne:
                if (!execute_comparison_instruction<Op::Ne>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Lt:
                if (!execute_comparison_instruction<Op::Lt>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Le:
                if (!execute_comparison_instruction<Op::Le>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Gt:
                if (!execute_comparison_instruction<Op::Gt>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Ge:
                if (!execute_comparison_instruction<Op::Ge>(stack, ip, ins)) {
                    return;
                }
                break;

            case Op::Is: {
                const Value& type = stack._local(GET_C(ins));
                if (!type.is_class()) {
                    error = "ip=" + std::to_string(ip) + ": right operand of 'is' must be class, got " +
                            type_name(type.type);
                    return;
                }
                stack._set_local(GET_A(ins), Value(is_instance_of(stack._local(GET_B(ins)), type.as_class())));
                ++ip;
                break;
            }

            case Op::Jump:
                ip = GET_Ax(ins);
                break;

            case Op::TestFalse:
            case Op::TestTrue: {
                const Value condition = stack._local(GET_A(ins));
                bool boolean = false;
                if (!to_bool(condition, boolean)) {
                    return;
                }
                const bool execute_jump = GET_OP(ins) == Op::TestTrue ? boolean : !boolean;
                if (execute_jump) {
                    // Test instructions are always emitted immediately before their Jump. Read its long target
                    // directly so a taken conditional branch does not require another VM dispatch.
                    const Instruction jump = active_function.code[static_cast<std::size_t>(ip + 1)];
                    ip = GET_Ax(jump);
                } else {
                    ip += 2;
                }
                break;
            }

            case Op::TestNotNull: {
                if (!stack._local(GET_A(ins)).is_null()) {
                    const Instruction jump = active_function.code[static_cast<std::size_t>(ip + 1)];
                    ip = GET_Ax(jump);
                } else {
                    ip += 2;
                }
                break;
            }

            case Op::TestCompare: {
                const int encoded = GET_A(ins);
                const Op comparison = static_cast<Op>(static_cast<int>(Op::Eq) + encoded % 6);
                const Value left = stack._local(GET_B(ins));
                const Value right = GET_K(ins) ? Value(static_cast<std::int64_t>(GET_C(ins)))
                                               : stack._local(GET_C(ins));
                bool matched;
                if (left.is_int() && right.is_int()) {
                    const std::int64_t lhs = left.as_int();
                    const std::int64_t rhs = right.as_int();
                    switch (comparison) {
                        case Op::Eq: matched = lhs == rhs; break;
                        case Op::Ne: matched = lhs != rhs; break;
                        case Op::Lt: matched = lhs < rhs; break;
                        case Op::Le: matched = lhs <= rhs; break;
                        case Op::Gt: matched = lhs > rhs; break;
                        case Op::Ge: matched = lhs >= rhs; break;
                        default: matched = false; break;
                    }
                } else {
                    Value result = Value::null();
                    if (!compare(comparison, left, right, result)) {
                        return;
                    }
                    matched = result.as_bool();
                }
                const bool take_jump = matched == (encoded >= 6);
                ip = take_jump ? GET_Ax(active_function.code[static_cast<std::size_t>(ip + 1)]) : ip + 2;
                break;
            }

            case Op::TestEqInt: {
                const Value& source = stack._local(GET_A(ins));
                const std::int64_t immediate = GET_Bx(ins);
                bool equal;
                if (source.is_int()) {
                    equal = source.as_int() == immediate;
                } else {
                    const Value operand = source;
                    Value result = Value::null();
                    if (!compare_impl<Op::Eq>(operand, Value(immediate), result)) {
                        return;
                    }
                    equal = result.as_bool();
                }
                ip = equal ? ip + 2 : GET_Ax(active_function.code[static_cast<std::size_t>(ip + 1)]);
                break;
            }

            case Op::TestLtIntK: {
                const Value& source = stack._local(GET_A(ins));
                const Value& bound = active_function.constants[GET_Bx(ins)];
                bool less;
                if (source.is_int()) {
                    less = source.as_int() < bound.as_int();
                } else {
                    const Value operand = source;
                    Value result = Value::null();
                    if (!compare_impl<Op::Lt>(operand, bound, result)) {
                        return;
                    }
                    less = result.as_bool();
                }
                ip = less ? ip + 2 : GET_Ax(active_function.code[static_cast<std::size_t>(ip + 1)]);
                break;
            }

            case Op::MakeClosure: {
                const int destination = GET_A(ins);
                const int prototype_index = GET_Bx(ins);

                ClosureObject* closure = instantiate_closure(active_unit, prototype_index);

                Value value = Value::from_function(closure);
                stack._set_local(destination, value);
                ++ip;
                break;
            }

            case Op::MakeClass: {
                const int destination = GET_A(ins);
                const int prototype_index = GET_Bx(ins);

                const RuntimeClassPrototype& prototype = classes[prototype_index];
                const StringValue class_name = make_string_value(prototype.name);
                auto name_root = gc.root(class_name.as_value());
                ClassObject* class_object = make_class(class_name);
                auto root = gc.root(class_object);
                for (std::size_t i = 0; i < prototype.method_count; ++i) {
                    const RuntimeClassMethodPrototype& method = prototype.methods[i];
                    const StringValue method_name = make_string_value(method.name);
                    auto method_name_root = gc.root(method_name.as_value());
                    ClosureObject* closure = instantiate_closure(active_unit, method.function_prototype);
                    class_object->set_method(method_name, closure);
                }

                Value value = Value::from_class(class_object);
                stack._set_local(destination, value);
                ++ip;
                break;
            }

            case Op::SetClassBase: {
                const Value& class_value = stack._local(GET_A(ins));
                const Value& base_value = stack._local(GET_B(ins));
                if (!class_value.is_class()) {
                    error = "ip=" + std::to_string(ip) + ": inheritance target must be class";
                    return;
                }
                if (!base_value.is_class()) {
                    error =
                        "ip=" + std::to_string(ip) + ": extends expects class value, got " + type_name(base_value.type);
                    return;
                }
                ClassObject* class_object = class_value.as_class();
                ClassObject* base_object = base_value.as_class();
                if (!class_object->set_base(base_object)) {
                    error = "ip=" + std::to_string(ip) + ": inheritance cycle involving class " +
                            host_string(class_object->class_name);
                    return;
                }
                ++ip;
                break;
            }

            case Op::NewObject: {
                const int destination = GET_A(ins);
                const Value& class_value = stack._local(GET_B(ins));
                if (!class_value.is_class()) {
                    error =
                        "ip=" + std::to_string(ip) + ": new expects class value, got " + type_name(class_value.type);
                    return;
                }
                if (!class_value.as_class()->can_use_new()) {
                    error = "ip=" + std::to_string(ip) + ": class " + host_string(class_value.as_class()->class_name) +
                            " cannot be used with new";
                    return;
                }
                Value value = Value::from_instance(allocate<ObjectInstance>(class_value.as_class()));
                stack._set_local(destination, value);
                ++ip;
                break;
            }

            case Op::MakePlainObject: {
                const int destination = GET_A(ins);
                stack._set_local(destination, Value::from_plain_object(allocate<PlainObject>()));
                ++ip;
                break;
            }

            case Op::MakeArray: {
                stack._set_local(GET_A(ins), make_array(*this));
                ++ip;
                break;
            }

            case Op::ArrayAppend: {
                static_cast<ArrayObject*>(stack._local(GET_A(ins)).as_instance())->push(stack._local(GET_B(ins)));
                ++ip;
                break;
            }

            case Op::GetUpvalue: {
                const int destination = GET_A(ins);
                const int index = GET_B(ins);
                stack._set_local(destination, read_upvalue(*call_stack.back().closure->upvalues[index]));
                ++ip;
                break;
            }

            case Op::SetUpvalue: {
                const int index = GET_A(ins);
                const int source = GET_B(ins);
                write_upvalue(*call_stack.back().closure->upvalues[index], stack._local(source));
                ++ip;
                break;
            }

            case Op::CloseUpvalues:
                close_upvalues(thread, static_cast<std::size_t>(stack.fp + GET_A(ins)));
                ++ip;
                break;

            case Op::GetGlobal:
            case Op::GetGlobalConst: {
                const Op global_op = GET_OP(ins);
                const int destination = GET_A(ins);
                const Value name_value = global_op == Op::GetGlobalConst
                                             ? constant(static_cast<std::size_t>(GET_Bx(ins)))
                                             : stack._local(GET_B(ins));
                if (!name_value.is_string()) {
                    error = "ip=" + std::to_string(ip) + ": global name must be string";
                    return;
                }
                const StringValue name = StringValue::from_value(name_value);
                const std::size_t name_hash = global_op == Op::GetGlobalConst
                                                  ? active_function.constant_hashes[GET_Bx(ins)]
                                                  : ValueHash{}(name_value);
                const Value* value = find_global_value(name, name_hash);
                if (value == nullptr) {
                    error = "ip=" + std::to_string(ip) + ": undefined global '" + host_string(name) + "'";
                    return;
                }
                stack._set_local(destination, *value);
                ++ip;
                break;
            }

            case Op::GetVararg: {
                const int destination = GET_A(ins);
                const int index = GET_B(ins);
                const Value value = index < vararg_count ? stack._at(vararg_base + index) : Value::null();
                stack._set_local(destination, value);
                ++ip;
                break;
            }

            case Op::Call: {
                if (!check_call_depth(thread)) {
                    return;
                }
                int nargs = GET_A(ins);
                int target = GET_Bx(ins);
                // 参数已由调用者压在栈顶：stack[sp-nargs .. sp-1]
                // 保存帧元信息到 call_stack，参数成为被调函数的 local[0..nargs-1]
                const int frame_base = stack.size() - nargs;
                call_stack.push_back({ip + 1, stack.fp, frame_base, vararg_base, vararg_count,
                    static_cast<std::uint32_t>(nargs), nullptr});
                stack.fp = frame_base;
                vararg_base = 0;
                vararg_count = 0;
                ip = target;
                break;
            }

            case Op::CallValue: {
                const int base = GET_A(ins);
                const int function_register = GET_B(ins);
                const int nargs = GET_C(ins);
                const Value& callee = stack._local(function_register);
                if (!begin_value_call(thread, base, base, callee, nargs)) {
                    return;
                }
                refresh_active_function();
                break;
            }

            case Op::CallValueVararg: {
                const int base = GET_A(ins);
                const int function_register = GET_B(ins);
                const int fixed_count = GET_C(ins);
                if (vararg_count > static_cast<int>(MASK_C) - fixed_count) {
                    error = "ip=" + std::to_string(ip) + ": too many expanded function arguments";
                    return;
                }
                const Value callee = stack._local(function_register);
                const int expanded_top = stack.fp + base + fixed_count + vararg_count;
                stack.reserve(expanded_top);
                if (expanded_top > stack.size()) {
                    stack._set_top(expanded_top);
                }
                for (int i = 0; i < vararg_count; ++i) {
                    stack._set_local(base + fixed_count + i, stack._at(vararg_base + i));
                }
                const int nargs = fixed_count + vararg_count;
                if (!begin_value_call(thread, base, base, callee, nargs)) {
                    return;
                }
                refresh_active_function();
                break;
            }

            case Op::CallValueResults: {
                const int function = GET_A(ins);
                const int nargs = stack.size() - (stack.fp + function + 1);
                if (nargs > static_cast<int>(MASK_C)) {
                    error = "ip=" + std::to_string(ip) + ": too many expanded function arguments";
                    return;
                }
                const Value callee = stack._local(function);
                if (!begin_value_call(thread, function + 1, function, callee, nargs)) {
                    return;
                }
                refresh_active_function();
                break;
            }

            case Op::PrepareIterator: {
                const int iterator_register = GET_A(ins);
                const int callable_register = GET_B(ins);
                const Value iterable = stack._local(iterator_register);
                Value iterator = Value::null();
                Value callable = Value::null();
                if (!prepare_iterator(iterable, iterator, callable)) {
                    return;
                }

                stack._set_local(iterator_register, iterator);
                stack._set_local(callable_register, callable);
                ++ip;
                break;
            }

            case Op::CallIterator: {
                const int base = GET_A(ins);
                const Value iterator = stack._local(GET_B(ins));
                const Value callable = stack._local(GET_C(ins));
                bool called = false;
                if (iterator.is_function()) {
                    called = begin_closure_call(thread, base, base, callable.as_closure(), 0);
                } else {
                    stack._set_local(base, iterator);
                    called = begin_closure_call(thread, base, base, callable.as_closure(), 1);
                }
                if (!called) {
                    return;
                }
                refresh_active_function();
                break;
            }

            case Op::TestNoResults: {
                const int result_start = stack.fp + GET_A(ins);
                const int actual = stack.size() - result_start;
                if (actual == 0) {
                    const Instruction jump = active_function.code[static_cast<std::size_t>(ip + 1)];
                    stack._set_top(stack.fp + static_cast<int>(active_prototype->stack_size));
                    ip = GET_Ax(jump);
                } else {
                    ip += 2;
                }
                break;
            }

            case Op::AdjustResults: {
                const int base = GET_A(ins);
                const int expected = GET_B(ins);
                const int result_start = stack.fp + base;
                const int actual = stack.size() - result_start;
                if (actual < expected) {
                    for (int i = actual; i < expected; ++i) {
                        stack._set_at(result_start + i, Value::null());
                    }
                }
                stack._set_top(stack.fp + static_cast<int>(active_prototype->stack_size));
                ++ip;
                break;
            }

            case Op::Ret: {
                int nret = GET_A(ins);
                finish_code_return(thread, 0, nret);
                refresh_active_function();
                break;
            }

            case Op::ReturnValue: {
                const int source = GET_A(ins);
                const int count = GET_B(ins);

                // 返回值已在当前栈帧中；按重叠方向直接搬到调用者的返回槽。
                finish_code_return(thread, source, count);
                refresh_active_function();
                break;
            }

            case Op::ReturnVararg: {
                const int source = GET_A(ins);
                const int fixed_count = GET_B(ins);
                finish_code_vararg_return(thread, source, fixed_count);
                refresh_active_function();
                break;
            }

            case Op::ReturnCall: {
                const int source = GET_A(ins);
                const int count = stack.size() - (stack.fp + source);
                finish_code_return(thread, source, count);
                refresh_active_function();
                break;
            }

            case Op::YieldValue:
            case Op::YieldVararg: {
                if (active_thread == main_thread) {
                    error = "ip=" + std::to_string(ip) + ": yield is not allowed on the main thread";
                    return;
                }
                const bool crosses_c_function = std::any_of(call_stack.begin(), call_stack.end(),
                    [](const FrameInfo& frame) { return frame.closure != nullptr && frame.closure->is_c_function(); });
                if (crosses_c_function) {
                    error = "ip=" + std::to_string(ip) + ": cannot yield across a C function call";
                    return;
                }
                thread.yield_source = stack.fp + GET_A(ins);
                thread.yield_fixed_count = GET_B(ins);
                thread.yield_varargs = GET_OP(ins) == Op::YieldVararg;
                ++ip;
                thread.set_state(ThreadState::Suspended);
                return;
            }
        }
    }
}
} // namespace alang

#undef ALANG_STRINGIFY
#undef ALANG_STRINGIFY_DETAIL
