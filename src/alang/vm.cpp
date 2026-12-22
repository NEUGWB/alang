#include "alang/vm.h"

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
#include <limits>
#include <stdexcept>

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
    if (unit == nullptr || function >= unit->function_prototypes.size() || instruction < 0) {
        return false;
    }
    const FunctionPrototype& prototype = unit->function_prototypes[function];
    const std::size_t pc = static_cast<std::size_t>(instruction);
    if (pc >= prototype.lines.size() || prototype.lines[pc] == 0 || unit->source_name.empty()) {
        return false;
    }
    result = {unit->source_name.view(), prototype.lines[pc]};
    return true;
}

bool append_error_source_frame(ErrorObject& error, const CompiledUnit* unit, std::size_t function, int instruction) {
    SourceLocation location;
    if (!source_location(unit, function, instruction, location)) {
        return false;
    }
    ErrorFrame frame;
    frame.kind = function == 0 ? ErrorFrameKind::Chunk : ErrorFrameKind::Function;
    frame.source = unit->source_name;
    frame.function = unit->function_prototypes[function].name;
    frame.line = location.line;
    frame.function_index = static_cast<std::uint32_t>(function);
    error.frames.push_back(frame);
    return true;
}

void append_error_c_function_frame(ErrorObject& error, const ClosureObject* closure) {
    if (closure == nullptr || !closure->is_c_function()) {
        return;
    }
    ErrorFrame frame;
    frame.kind = ErrorFrameKind::CFunction;
    frame.c_function = reinterpret_cast<std::uintptr_t>(closure->c_function);
    error.frames.push_back(frame);
}

bool append_error_source_frame(ErrorObject& error, const ClosureObject* closure, int instruction) {
    return closure != nullptr && append_error_source_frame(error, closure->unit, closure->function, instruction);
}

bool source_location(const ClosureObject* closure, int instruction, SourceLocation& result) {
    return closure != nullptr && source_location(closure->unit, closure->function, instruction, result);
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
            std::snprintf(buffer, sizeof(buffer), "type=function function@%llu", (unsigned long long)v.as_function());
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
                static_cast<unsigned long long>(value.as_function()));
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
            // 普通对象当前恒为真；以后可在这里接入显式 __bool__ 协议。
            return Value(true);
        case ValueType::Function:
        case ValueType::CFunction:
            return Value(true);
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

enum class NumericOrder {
    Less,
    Equal,
    Greater,
    Unordered,
};

NumericOrder compare_int_float(std::int64_t integer, double floating) noexcept {
    if (std::isnan(floating)) {
        return NumericOrder::Unordered;
    }

    constexpr double int64_min = -9223372036854775808.0;
    constexpr double int64_limit = 9223372036854775808.0;
    if (floating < int64_min) {
        return NumericOrder::Greater;
    }
    if (floating >= int64_limit) {
        return NumericOrder::Less;
    }

    const std::int64_t truncated = static_cast<std::int64_t>(floating);
    if (integer < truncated) {
        return NumericOrder::Less;
    }
    if (integer > truncated) {
        return NumericOrder::Greater;
    }

    const double integral = static_cast<double>(truncated);
    if (floating == integral) {
        return NumericOrder::Equal;
    }
    return floating > integral ? NumericOrder::Less : NumericOrder::Greater;
}

NumericOrder compare_numeric(const Value& lhs, const Value& rhs) noexcept {
    if (lhs.is_int() && rhs.is_int()) {
        const std::int64_t left = lhs.as_int();
        const std::int64_t right = rhs.as_int();
        return left < right ? NumericOrder::Less : left > right ? NumericOrder::Greater : NumericOrder::Equal;
    }
    if (lhs.is_int()) {
        return compare_int_float(lhs.as_int(), rhs.as_float());
    }
    if (rhs.is_int()) {
        const NumericOrder order = compare_int_float(rhs.as_int(), lhs.as_float());
        return order == NumericOrder::Less      ? NumericOrder::Greater
               : order == NumericOrder::Greater ? NumericOrder::Less
                                                : order;
    }

    const double left = lhs.as_float();
    const double right = rhs.as_float();
    if (std::isnan(left) || std::isnan(right)) {
        return NumericOrder::Unordered;
    }
    return left < right ? NumericOrder::Less : left > right ? NumericOrder::Greater : NumericOrder::Equal;
}

bool values_equal(const Value& lhs, const Value& rhs) {
    const bool numeric = both_number_types(lhs.type, rhs.type);
    if (numeric) {
        return compare_numeric(lhs, rhs) == NumericOrder::Equal;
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
            const NumericOrder order = compare_numeric(lhs, rhs);
            if constexpr (operation == Op::Lt) {
                return Value(order == NumericOrder::Less);
            } else if constexpr (operation == Op::Le) {
                return Value(order == NumericOrder::Less || order == NumericOrder::Equal);
            } else if constexpr (operation == Op::Gt) {
                return Value(order == NumericOrder::Greater);
            } else {
                return Value(order == NumericOrder::Greater || order == NumericOrder::Equal);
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
    const Value& argument = vm.current_thread()->stack.local(0);
    const std::string text = print_text(argument);
    std::FILE* output = vm.output();
    if ((!text.empty() && std::fwrite(text.data(), 1, text.size(), output) != text.size()) ||
        std::fputc('\n', output) == EOF) {
        thread.set_error("ip=" + std::to_string(thread.ip) + ": print failed");
    }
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

const char* op_name(Op op) {
    switch (op) {
        case Op::Move:
            return "Move";
        case Op::LoadConst:
            return "LoadConst";
        case Op::LoadInt:
            return "LoadInt";
        case Op::Add:
            return "Add";
        case Op::Sub:
            return "Sub";
        case Op::Mul:
            return "Mul";
        case Op::Div:
            return "Div";
        case Op::IDiv:
            return "IDiv";
        case Op::Mod:
            return "Mod";
        case Op::BitAnd:
            return "BitAnd";
        case Op::BitOr:
            return "BitOr";
        case Op::BitXor:
            return "BitXor";
        case Op::Shl:
            return "Shl";
        case Op::Shr:
            return "Shr";
        case Op::Positive:
            return "Positive";
        case Op::Negative:
            return "Negative";
        case Op::BitNot:
            return "BitNot";
        case Op::Not:
            return "Not";
        case Op::GetMember:
            return "GetMember";
        case Op::GetMemberConst:
            return "GetMemberConst";
        case Op::SetMember:
            return "SetMember";
        case Op::SetField:
            return "SetField";
        case Op::CallMember:
            return "CallMember";
        case Op::CallMemberVararg:
            return "CallMemberVararg";
        case Op::Eq:
            return "Eq";
        case Op::Ne:
            return "Ne";
        case Op::Lt:
            return "Lt";
        case Op::Le:
            return "Le";
        case Op::Gt:
            return "Gt";
        case Op::Ge:
            return "Ge";
        case Op::Is:
            return "Is";
        case Op::Jump:
            return "Jump";
        case Op::TestFalse:
            return "TestFalse";
        case Op::TestTrue:
            return "TestTrue";
        case Op::MakeClosure:
            return "MakeClosure";
        case Op::MakeClass:
            return "MakeClass";
        case Op::SetClassBase:
            return "SetClassBase";
        case Op::NewObject:
            return "NewObject";
        case Op::MakePlainObject:
            return "MakePlainObject";
        case Op::GetUpvalue:
            return "GetUpvalue";
        case Op::SetUpvalue:
            return "SetUpvalue";
        case Op::CloseUpvalues:
            return "CloseUpvalues";
        case Op::GetGlobal:
            return "GetGlobal";
        case Op::GetGlobalConst:
            return "GetGlobalConst";
        case Op::GetVararg:
            return "GetVararg";
        case Op::Call:
            return "Call";
        case Op::CallValue:
            return "CallValue";
        case Op::CallValueVararg:
            return "CallValueVararg";
        case Op::PrepareIterator:
            return "PrepareIterator";
        case Op::CallIterator:
            return "CallIterator";
        case Op::TestNoResults:
            return "TestNoResults";
        case Op::AdjustResults:
            return "AdjustResults";
        case Op::Ret:
            return "Ret";
        case Op::ReturnValue:
            return "ReturnValue";
        case Op::ReturnVararg:
            return "ReturnVararg";
        case Op::YieldValue:
            return "YieldValue";
        case Op::YieldVararg:
            return "YieldVararg";
        case Op::Halt:
            return "Halt";
    }
    return "?";
}

void dump_function(const FunctionPrototype& prototype, std::size_t function, std::FILE* output) {
    std::fprintf(output, "\n=== P%zu constants (%zu) ===\n", function, prototype.constants.size());
    for (std::size_t i = 0; i < prototype.constants.size(); ++i) {
        const std::string text = value_text(prototype.constants[i]);
        std::fprintf(output, "K%-3zu %s\n", i, text.c_str());
    }

    std::fprintf(output, "\n=== P%zu bytecode (%zu instructions) ===\n", function, prototype.code.size());
    for (std::size_t pc = 0; pc < prototype.code.size(); ++pc) {
        const Instruction instruction = prototype.code[pc];
        const Op op = GET_OP(instruction);
        const int a = GET_A(instruction);
        const int b = GET_B(instruction);
        const int c = GET_C(instruction);
        const int bx = GET_Bx(instruction);
        const int ax = GET_Ax(instruction);
        const unsigned line = pc < prototype.lines.size() ? prototype.lines[pc] : 0;
        std::fprintf(output, "%04zu  %08X  line=%-5u %-17s ", pc, static_cast<unsigned>(instruction), line,
            op_name(op));

        switch (op) {
            case Op::Move:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::LoadConst:
                std::fprintf(output, "r%d, K%d", a, bx);
                break;
            case Op::LoadInt:
                std::fprintf(output, "r%d, %d", a, bx);
                break;
            case Op::Add:
            case Op::Sub:
            case Op::Mul:
            case Op::Div:
            case Op::IDiv:
            case Op::Mod:
            case Op::BitAnd:
            case Op::BitOr:
            case Op::BitXor:
            case Op::Shl:
            case Op::Shr:
            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge:
            case Op::Is:
                std::fprintf(output, "r%d, r%d, r%d", a, b, c);
                break;
            case Op::Positive:
            case Op::Negative:
            case Op::BitNot:
            case Op::Not:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::GetMember:
                std::fprintf(output, "r%d, r%d, name=r%d", a, b, c);
                break;
            case Op::GetMemberConst:
                std::fprintf(output, "r%d, K%d", a, bx);
                break;
            case Op::SetMember:
                std::fprintf(output, "r%d, r%d, name=r%d", a, b, c);
                break;
            case Op::SetField:
                std::fprintf(output, "r%d, r%d, key=r%d", a, b, c);
                break;
            case Op::CallMember:
                std::fprintf(output, "base=r%d, name=r%d, nargs=%d", a, b, c);
                break;
            case Op::CallMemberVararg:
                std::fprintf(output, "base=r%d, name=r%d, fixed=%d", a, b, c);
                break;
            case Op::Jump:
                std::fprintf(output, "%d", ax);
                break;
            case Op::TestFalse:
            case Op::TestTrue:
                std::fprintf(output, "r%d", a);
                break;
            case Op::MakeClosure:
                std::fprintf(output, "r%d, P%d", a, bx);
                break;
            case Op::MakeClass:
                std::fprintf(output, "r%d, C%d", a, bx);
                break;
            case Op::SetClassBase:
            case Op::NewObject:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::MakePlainObject:
                std::fprintf(output, "r%d", a);
                break;
            case Op::GetUpvalue:
                std::fprintf(output, "r%d, U%d", a, b);
                break;
            case Op::SetUpvalue:
                std::fprintf(output, "U%d, r%d", a, b);
                break;
            case Op::CloseUpvalues:
                std::fprintf(output, "r%d+", a);
                break;
            case Op::GetGlobal:
                std::fprintf(output, "r%d, name=r%d", a, b);
                break;
            case Op::GetGlobalConst:
                std::fprintf(output, "r%d, K%d", a, bx);
                break;
            case Op::GetVararg:
                std::fprintf(output, "r%d, vararg[%d]", a, b);
                break;
            case Op::Call:
                std::fprintf(output, "nargs=%d, target=%d", a, bx);
                break;
            case Op::CallValue:
                std::fprintf(output, "base=r%d, function=r%d, nargs=%d", a, b, c);
                break;
            case Op::CallValueVararg:
                std::fprintf(output, "base=r%d, function=r%d, fixed=%d", a, b, c);
                break;
            case Op::PrepareIterator:
                std::fprintf(output, "iterator=r%d, callable=r%d", a, b);
                break;
            case Op::CallIterator:
                std::fprintf(output, "base=r%d, iterator=r%d, callable=r%d", a, b, c);
                break;
            case Op::TestNoResults:
                std::fprintf(output, "base=r%d", a);
                break;
            case Op::AdjustResults:
                std::fprintf(output, "base=r%d, count=%d", a, b);
                break;
            case Op::Ret:
                std::fprintf(output, "nret=%d", a);
                break;
            case Op::ReturnValue:
            case Op::ReturnVararg:
            case Op::YieldValue:
            case Op::YieldVararg:
                std::fprintf(output, "base=r%d, count=%d", a, b);
                break;
            case Op::Halt:
                break;
        }
        std::fputc('\n', output);
    }
}

void dump_bytecode(const CompiledUnit& unit, std::FILE* output) {
    std::fprintf(output, "=== source %s ===\n", unit.source_name.empty() ? "<unknown>" : unit.source_name.c_str());
    std::fprintf(output, "=== function prototypes (%zu) ===\n", unit.function_prototypes.size());
    for (std::size_t i = 0; i < unit.function_prototypes.size(); ++i) {
        const FunctionPrototype& prototype = unit.function_prototypes[i];
        const char* name = prototype.name.empty() ? (i == 0 ? "<chunk>" : "<anonymous>") : prototype.name.c_str();
        std::fprintf(output, "P%-3zu name=%s entry=%llu arity=%zu stack=%zu variadic=%s upvalues=%zu code=%zu", i, name,
            static_cast<unsigned long long>(prototype.entry), prototype.arity, prototype.stack_size,
            prototype.variadic ? "true" : "false", prototype.upvalues.size(), prototype.code.size());
        for (const UpvalueDescriptor& upvalue : prototype.upvalues) {
            std::fprintf(output, " [%s:%u:%s]", upvalue.from_local ? "local" : "upvalue",
                static_cast<unsigned>(upvalue.index), upvalue.name.empty() ? "?" : upvalue.name.c_str());
        }
        std::fputc('\n', output);
    }

    std::fprintf(output, "\n=== class prototypes (%zu) ===\n", unit.class_prototypes.size());
    for (std::size_t i = 0; i < unit.class_prototypes.size(); ++i) {
        const ClassPrototype& prototype = unit.class_prototypes[i];
        std::fprintf(output, "C%-3zu name=%s methods=%zu\n", i, prototype.name.c_str(), prototype.methods.size());
        for (const ClassMethodPrototype& method : prototype.methods) {
            std::fprintf(output, "      method %s prototype=%zu\n", method.name.c_str(), method.function_prototype);
        }
    }

    for (std::size_t i = 0; i < unit.function_prototypes.size(); ++i) {
        dump_function(unit.function_prototypes[i], i, output);
    }
    std::fputc('\n', output);
}

void dump_bytecode(const VM& vm, std::FILE* output) {
    std::fprintf(output, "=== globals (%zu) ===\n", vm.globals.size());
    for (const auto& global : vm.globals) {
        const std::string name = print_text(global.first);
        const std::string value = value_text(global.second);
        std::fprintf(output, "%s = %s\n", name.c_str(), value.c_str());
    }

    const CompiledUnit* unit = vm.host_unit;
    for (auto it = vm.current_thread()->stack.rbegin(); it != vm.current_thread()->stack.rend(); ++it) {
        if (it->is_bytecode_function()) {
            unit = it->as_closure()->unit;
            break;
        }
    }
    if (unit != nullptr) {
        std::fputc('\n', output);
        dump_bytecode(*unit, output);
    }
}

void CompiledUnit::trace(GarbageCollector& collector) {
    collector.mark(source_name);
    for (const FunctionPrototype& prototype : function_prototypes) {
        collector.mark(prototype.name);
        for (const LocalDebugInfo& local : prototype.locals) {
            collector.mark(local.name);
        }
        for (const UpvalueDescriptor& upvalue : prototype.upvalues) {
            collector.mark(upvalue.name);
        }
        for (const Value& constant : prototype.constants) {
            collector.mark(constant);
        }
    }
    for (const ClassPrototype& prototype : class_prototypes) {
        collector.mark(prototype.name);
        for (const ClassMethodPrototype& method : prototype.methods) {
            collector.mark(method.name);
        }
    }
}

VM::VM()
    : gc(*this), host_unit(gc.allocate<CompiledUnit>()), code(host_unit->function_prototypes.front().code),
      constants(host_unit->function_prototypes.front().constants), function_prototypes(host_unit->function_prototypes),
      class_prototypes(host_unit->class_prototypes) {
    register_types(*this);
    const StringValue thread_class_name = make_string_value(THREAD_GLOBAL_NAME);
    auto thread_class_name_root = gc.root(thread_class_name.as_value());
    thread_class = make_class(thread_class_name, false);
    main_thread = gc.allocate<Thread>(this, thread_class, nullptr, ThreadState::Running);
    active_thread = main_thread;
    register_error(*this);
    define_global(VERSION_GLOBAL_NAME, make_string(version_string()));
    define_global(PRINT_GLOBAL_NAME, make_c_function(builtin_print, 1));
    define_global(CALL_GLOBAL_NAME, make_c_function(builtin_call, 1));
    register_loaders(*this);
    register_string(*this);
    register_thread(*this);
    register_debug(*this);
}

VM::~VM() = default;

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

void VM::define_global(std::string_view name, const Value& value) {
    const Value rooted_value = value;
    auto value_root = gc.root(rooted_value);
    const StringValue global_name = make_string_value(name);
    set_value_field(globals, global_name, rooted_value);
}

int VM::loadstring(std::string_view source, std::string_view source_name) {
    std::string generated_name;
    if (source_name.empty()) {
        generated_name = "<dostring:" + std::to_string(next_string_source++) + ">";
        source_name = generated_name;
    }
    try {
        StatementList statements = Parser(source).parse_program();
        Compiler compiler(*this);
        return compiler.compile(statements, source_name);
    } catch (const ParseError& error) {
        throw ParseError(source_name, error.line(), error.column(), error.message(), error.incomplete());
    }
}

int VM::loadfile(std::string_view filename) {
    if (filename.find('\0') != std::string_view::npos) {
        throw std::runtime_error("file name contains a null byte");
    }
    const std::string path(filename);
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
    return loadstring(source, filename);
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

void VM::attach_error_trace(ErrorObject& error, const Thread& thread, int instruction) const {
    if (!error.frames.empty()) {
        return;
    }
    if (!thread.call_stack.empty()) {
        const FrameInfo& current = thread.call_stack.back();
        append_error_c_function_frame(error, current.closure);
        if (current.closure != nullptr && current.closure->is_bytecode()) {
            append_error_source_frame(error, current.closure, instruction);
        }

        for (std::size_t i = thread.call_stack.size(); i > 1; --i) {
            const FrameInfo& callee = thread.call_stack[i - 1];
            const FrameInfo& caller = thread.call_stack[i - 2];
            append_error_c_function_frame(error, caller.closure);
            if (caller.closure != nullptr && caller.closure->is_bytecode()) {
                const int caller_instruction = callee.ret_ip - 1;
                append_error_source_frame(error, caller.closure, caller_instruction);
            }
        }
    }
}

bool VM::is_error(const Value& value) const noexcept {
    return value.is_instance() && dynamic_cast<const ErrorObject*>(value.as_instance()) != nullptr;
}

void VM::add_host_root(const Value* value) {
    if (value == nullptr || std::find(host_roots.begin(), host_roots.end(), value) != host_roots.end()) {
        return;
    }
    host_roots.push_back(value);
}

void VM::remove_host_root(const Value* value) noexcept {
    const auto found = std::find(host_roots.begin(), host_roots.end(), value);
    if (found != host_roots.end()) {
        host_roots.erase(found);
    }
}

void VM::retain_host_value(const Value& value) {
    if (!value.is_object()) {
        return;
    }
    const auto found = std::find_if(retained_host_values.begin(), retained_host_values.end(),
        [&](const Value& item) { return item.type == value.type && item.as_object() == value.as_object(); });
    if (found == retained_host_values.end()) {
        retained_host_values.push_back(value);
    }
}

void VM::release_host_value(const Value& value) noexcept {
    if (!value.is_object()) {
        return;
    }
    const auto found = std::find_if(retained_host_values.begin(), retained_host_values.end(),
        [&](const Value& item) { return item.type == value.type && item.as_object() == value.as_object(); });
    if (found != retained_host_values.end()) {
        retained_host_values.erase(found);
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
    if (unit == nullptr || function >= unit->function_prototypes.size()) {
        throw std::out_of_range("function prototype is outside compiled unit");
    }
    const FunctionPrototype& prototype = unit->function_prototypes[function];
    if (entry >= prototype.code.size()) {
        throw std::out_of_range("function entry is outside bytecode");
    }
    if (!prototype.upvalues.empty()) {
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

    std::vector<Value> rooted_captures;
    if (capture_count != 0) {
        rooted_captures.assign(captures, captures + capture_count);
    }
    std::size_t rooted_count = 0;
    try {
        for (; rooted_count < rooted_captures.size(); ++rooted_count) {
            add_host_root(&rooted_captures[rooted_count]);
        }

        ClosureObject* closure =
            allocate_extra<ClosureObject>(ClosureObject::extra_size(capture_count), function, arity, capture_count);
        auto closure_root = gc.root(closure);
        for (std::size_t i = 0; i < capture_count; ++i) {
            closure->set_upvalue(i, allocate<UpvalueObject>(rooted_captures[i]));
        }

        while (rooted_count != 0) {
            --rooted_count;
            remove_host_root(&rooted_captures[rooted_count]);
        }
        return Value::from_function(closure);
    } catch (...) {
        while (rooted_count != 0) {
            --rooted_count;
            remove_host_root(&rooted_captures[rooted_count]);
        }
        throw;
    }
}

UpvalueObject* VM::capture_upvalue(std::size_t stack_index) {
    auto& open_upvalues = active_thread->open_upvalues;
    const auto found = open_upvalues.find(stack_index);
    if (found != open_upvalues.end()) {
        return found->second;
    }
    UpvalueObject* upvalue = allocate<UpvalueObject>(active_thread, stack_index);
    open_upvalues.emplace(stack_index, upvalue);
    return upvalue;
}

void VM::close_upvalues(std::size_t first_stack_index) { close_upvalues(*active_thread, first_stack_index); }

void VM::close_upvalues(Thread& thread, std::size_t first_stack_index) {
    auto& open_upvalues = thread.open_upvalues;
    Stack& stack = thread.stack;
    for (auto it = open_upvalues.begin(); it != open_upvalues.end();) {
        UpvalueObject* upvalue = it->second;
        if (it->first < first_stack_index) {
            ++it;
            continue;
        }
        upvalue->close(stack.at(static_cast<int>(it->first)));
        it = open_upvalues.erase(it);
    }
}

ClosureObject* VM::instantiate_closure(CompiledUnit* unit, std::size_t function) {
    Stack& stack = active_thread->stack;
    ClosureObject* current_closure = active_thread->current_closure();
    const FunctionPrototype& prototype = unit->function_prototypes[function];

    const std::size_t upvalue_count = prototype.upvalues.size();
    ClosureObject* closure = allocate_extra<ClosureObject>(ClosureObject::extra_size(upvalue_count), unit, function,
        prototype.entry, prototype.arity, prototype.variadic, upvalue_count);
    auto root = gc.root(closure);
    for (std::size_t i = 0; i < upvalue_count; ++i) {
        const UpvalueDescriptor& descriptor = prototype.upvalues[i];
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
    auto& call_stack = thread.call_stack;
    int& ip = thread.ip;
    Stack& stack = thread.stack;
    const FunctionPrototype& prototype = closure->unit->function_prototypes[closure->function];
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
    while (active_thread->call_stack.size() > call_depth) {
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

int VM::push_closure(std::uint64_t entry, std::size_t arity, bool variadic) {
    Stack& stack = active_thread->stack;
    if (entry >= code.size()) {
        throw std::out_of_range("closure entry is outside VM code");
    }
    Value closure = make_function(entry, arity, variadic);
    const int slot = stack.size();
    stack.push(closure);
    return slot;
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

    // 被调帧必须位于当前宿主值之后。先复制参数，既不要求调用区间在
    // 栈顶，也不会让被调函数的局部变量覆盖其后的其他 chunk/value。
    try {
        stack.reserve(stack.size() + nargs);
        for (int i = 0; i < nargs; ++i) {
            const Value argument = stack.at(function_slot + 1 + i);
            stack.push(argument);
        }
    } catch (...) {
        stack.truncate(call_base);
        throw;
    }

    // begin_value_call 会把 ip + 1 保存为宿主返回地址。把当前 ip 放在
    // code 尾后，chunk 返回后 run 自然结束，而不会落入另一个 chunk。
    ip = 0;
    const Value& callee = stack.at(function_slot);
    if (!begin_value_call(thread, call_base, call_base, callee, nargs)) {
        stack.truncate(call_base);
        return false;
    }
    run_until(0);
    if (error.empty() && (!call_stack.empty() || active_thread->vararg_count != 0 || stack.fp != 0)) {
        error = "host-called function ended without returning";
    }
    if (!error.empty()) {
        unwind_calls(0);
        stack.truncate(call_base);
        return false;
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
    const Value callee = stack.at(function_slot);
    const int relative_function = function_slot - stack.fp;
    if (!begin_value_call(thread, relative_function + 1, relative_function, callee, nargs)) {
        return false;
    }
    if (call_stack.size() > call_depth) {
        run_until(call_depth);
    }
    if (!error.empty()) {
        unwind_calls(call_depth);
        return false;
    }
    if (call_stack.size() != call_depth) {
        error = "nested function ended without returning";
        unwind_calls(call_depth);
        return false;
    }

    result_count = stack.size() - function_slot;
    return true;
}

bool VM::get_member(const Value& receiver, const Value& key, Value& result) {
    ErrorSink error(*active_thread);
    const int caller_ip = active_thread->ip;
    const bool string_key = key.is_string();
    const StringValue name = string_key ? StringValue::from_value(key) : StringValue();

    if (receiver.is_dynamic_object()) {
        const FieldObject* object = receiver.as_dynamic_object();
        const ObjectInstance* instance = receiver.is_instance() ? receiver.as_instance() : nullptr;
        if (const Value* field = object->find_field(key)) {
            result = *field;
            return true;
        }
        if (string_key && instance != nullptr && instance->find_method(name) != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": member '" + host_string(name) +
                    "' is a method and must be called";
            return false;
        }
        if (const Value* getter = dynamic_object_metamethod(receiver, MetaMethod::Get)) {
            const Value arguments[] = {receiver, key};
            return invoke_metamethod(*getter, MetaMethod::Get, "member get", arguments, 2, result);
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
        if (string_key && class_value->find_class_member(name, result)) {
            return true;
        }
        if (!string_key) {
            if (const Value* field = class_value->find_field(key)) {
                result = *field;
                return true;
            }
            error = "ip=" + std::to_string(caller_ip) + ": class " + host_string(class_value->class_name) +
                    " has no field for key " + print_text(key);
            return false;
        }
        error = "ip=" + std::to_string(caller_ip) + ": class " + host_string(class_value->class_name) +
                " has no member '" + host_string(name) + "'";
        return false;
    }

    ClassObject* type = type_of(receiver);
    if (string_key && type->find_method(name) != nullptr) {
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
        if (object->find_field(key) != nullptr ||
            (string_key && instance != nullptr && instance->find_method(name) != nullptr)) {
            object->set_field(key, value);
            return true;
        }

        if (const Value* setter = dynamic_object_metamethod(receiver, MetaMethod::Set)) {
            Value ignored = Value::null();
            const Value arguments[] = {receiver, key, value};
            return invoke_metamethod(*setter, MetaMethod::Set, "member set", arguments, 3, ignored);
        }

        object->set_field(key, value);
        return true;
    }

    if (receiver.is_class()) {
        if (receiver.as_class()->frozen) {
            error = "ip=" + std::to_string(caller_ip) + ": cannot modify frozen object";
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
    stack.reserve(stack.size() + argument_count + 1);
    stack.push(callable);
    for (int index = 0; index < argument_count; ++index) {
        stack.push(arguments[index]);
    }
    const std::size_t call_depth = thread.call_stack.size();
    const int relative_function = call_slot - stack.fp;
    if (!begin_value_call(thread, relative_function + 1, relative_function, callable, argument_count)) {
        stack._set_top(saved_top);
        thread.ip = caller_ip;
        return false;
    }
    if (thread.call_stack.size() > call_depth) {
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
    if (thread.call_stack.size() != call_depth) {
        error = "ip=" + std::to_string(caller_ip) + ": " + std::string(operation_kind) +
                " metamethod ended without returning";
        unwind_calls(call_depth);
        stack._set_top(saved_top);
        thread.ip = caller_ip;
        return false;
    }

    const int result_count = stack.size() - call_slot;
    result = result_count == 0 ? Value::null() : stack._at(call_slot);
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
    const Value right = stack._local(c);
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
    const Value right = stack._local(GET_C(instruction));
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
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;

    if (!operand.is_dynamic_object()) {
        const char* conversion_error = nullptr;
        const Value boolean = bool_eval(operand, conversion_error);
        if (conversion_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + conversion_error;
            return false;
        }
        result = Value(!boolean.as_bool());
        return true;
    }

    bool found = false;
    if (!invoke_unary_metamethod(MetaMethod::Not, "unary", operand, result, found)) {
        return false;
    }
    if (!found) {
        // Object instances are truthy by default, so their logical negation is false.
        result = Value(false);
        return true;
    }

    const char* conversion_error = nullptr;
    result = bool_eval(result, conversion_error);
    if (conversion_error != nullptr) {
        error = "ip=" + std::to_string(caller_ip) + ": logical-not metamethod result " + conversion_error;
        return false;
    }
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

template <Op operation> bool VM::compare_impl(const Value& lhs, const Value& rhs, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;

    constexpr bool equality = operation == Op::Eq || operation == Op::Ne;
    const bool builtin_ordering = both_number_types(lhs.type, rhs.type) || (lhs.is_string() && rhs.is_string());

    if (!lhs.is_dynamic_object() && !rhs.is_dynamic_object()) {
        if constexpr (equality) {
            result = _cmp_eval<operation>(lhs, rhs);
            return true;
        } else {
            if (builtin_ordering) {
                result = _cmp_eval<operation>(lhs, rhs);
                return true;
            }
            error = "ip=" + std::to_string(caller_ip) + ": comparison operands must both be numeric or string";
            return false;
        }
    }

    MetaMethod metamethod = MetaMethod::Equal;
    if constexpr (operation == Op::Eq || operation == Op::Ne) {
        metamethod = MetaMethod::Equal;
    } else if constexpr (operation == Op::Lt || operation == Op::Gt) {
        metamethod = MetaMethod::Less;
    } else {
        metamethod = MetaMethod::LessEqual;
    }

    constexpr bool swap_operands = operation == Op::Gt || operation == Op::Ge;
    const Value& meta_left = swap_operands ? rhs : lhs;
    const Value& meta_right = swap_operands ? lhs : rhs;
    Value metamethod_result = Value::null();
    bool found = false;
    if (!invoke_binary_metamethod(metamethod, "comparison", meta_left, meta_right, metamethod_result, found)) {
        return false;
    }
    if (found) {
        const char* conversion_error = nullptr;
        result = bool_eval(metamethod_result, conversion_error);
        if (conversion_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": comparison metamethod result " + conversion_error;
            return false;
        }
        if constexpr (operation == Op::Ne) {
            result = Value(!result.as_bool());
        }
        return true;
    }

    if constexpr (equality) {
        result = _cmp_eval<operation>(lhs, rhs);
        return true;
    } else {
        if (builtin_ordering) {
            result = _cmp_eval<operation>(lhs, rhs);
            return true;
        }
        error = "ip=" + std::to_string(caller_ip) + ": comparison operands must both be numeric or string";
        return false;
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
    const Value right = stack._local(GET_C(instruction));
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

void VM::run() {
    ClosureObject* closure = active_thread->current_closure();
    CompiledUnit* unit = closure != nullptr && closure->is_bytecode() ? closure->unit : host_unit;
    const std::size_t function = closure != nullptr && closure->is_bytecode() ? closure->function : 0;
    FunctionPrototype& prototype = unit->function_prototypes[function];
    Stack& stack = active_thread->stack;
    const int frame_top = stack.fp + static_cast<int>(prototype.stack_size);
    stack.reserve(frame_top);
    stack.initialize_null(stack.size(), frame_top);
    stack._set_top(frame_top);
    run_until(std::numeric_limits<std::size_t>::max());
}

void VM::run_until(std::size_t call_depth) {
    // Only Compiler-produced bytecode reaches this loop. Pool indices,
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
    if (call_depth != std::numeric_limits<std::size_t>::max() && call_stack.size() <= call_depth) {
        return;
    }
    ClosureObject* current = active_thread->current_closure();
    ClosureObject* initial_closure = current != nullptr && current->is_bytecode() ? current : nullptr;
    CompiledUnit* active_unit = initial_closure != nullptr ? initial_closure->unit : host_unit;
    std::size_t active_function_index = initial_closure != nullptr ? initial_closure->function : 0;
    FunctionPrototype* active_prototype = &active_unit->function_prototypes[active_function_index];
    stack.reserve(stack.fp + static_cast<int>(active_prototype->stack_size));
    if (initial_closure != nullptr) {
        stack._set_top(stack.fp + static_cast<int>(active_prototype->stack_size));
    }
    const auto refresh_active_function = [&]() {
        ClosureObject* closure = active_thread->current_closure();
        closure = closure != nullptr && closure->is_bytecode() ? closure : nullptr;
        CompiledUnit* unit = closure != nullptr ? closure->unit : host_unit;
        const std::size_t function = closure != nullptr ? closure->function : 0;
        if (unit == active_unit && function == active_function_index) {
            return;
        }
        active_unit = unit;
        active_function_index = function;
        active_prototype = &active_unit->function_prototypes[active_function_index];
    };
    while (true) {
        if (call_depth != std::numeric_limits<std::size_t>::max() && call_stack.size() <= call_depth) {
            return;
        }
        if (thread.debug_hook != nullptr) {
            thread.debug_hook(*this, thread, thread.debug_hook_context);
        }
        FunctionPrototype& active_function = *active_prototype;
        const std::vector<Value>& constant_pool = active_function.constants;
        const std::vector<ClassPrototype>& classes = active_unit->class_prototypes;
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
                stack._set_local(a, constant_pool[bx]);
                ++ip;
                break;
            }

            case Op::LoadInt: {
                const int destination = GET_A(ins);
                stack._set_local_int(destination, static_cast<std::int64_t>(GET_Bx(ins)));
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
                const Value key = member_op == Op::GetMemberConst ? constant_pool[static_cast<std::size_t>(GET_Bx(ins))]
                                                                  : stack._local(GET_C(ins));
                if (member_op == Op::GetMemberConst && !key.is_string()) {
                    error = "ip=" + std::to_string(ip) + ": member name must be string";
                    return;
                }
                Value result = Value::null();
                if (!get_member(receiver, key, result)) {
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
                if (!receiver.as_dynamic_object()->set_field(stack._local(key_index), stack._local(source_index))) {
                    error = "ip=" + std::to_string(ip) + ": cannot modify frozen object";
                    return;
                }
                ++ip;
                break;
            }

            case Op::CallMember:
            case Op::CallMemberVararg: {
                const Op call_op = GET_OP(ins);
                const bool expands_varargs = call_op == Op::CallMemberVararg;
                const int base = GET_A(ins);
                const Value name_value = stack._local(GET_B(ins));
                if (!name_value.is_string()) {
                    error = "ip=" + std::to_string(ip) + ": member name must be string";
                    return;
                }
                const StringValue name = StringValue::from_value(name_value);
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

                // base 保存 receiver/返回值，显式参数位于 base+1 ... base+n。
                // ensure 可能扩容，必须先于取 receiver 引用。
                (void)stack._local(base + static_cast<int>(explicit_count));
                const Value receiver = stack._local(base);
                if (receiver.is_dynamic_object()) {
                    FieldObject* object = receiver.as_dynamic_object();
                    ObjectInstance* instance = receiver.is_instance() ? receiver.as_instance() : nullptr;
                    // 先沿 Class 继承链确定这个名字是否是 method。只有确实
                    // 覆盖 method 的对象函数字段才自动接收 receiver 参数。
                    ClosureObject* method = instance == nullptr ? nullptr : instance->find_method(name);
                    const Value* field = object->find_field(name);
                    if (field != nullptr) {
                        Value callee = *field;
                        if (!callee.is_function()) {
                            error = "ip=" + std::to_string(ip) + ": member '" + host_string(name) + "' is not callable";
                            return;
                        }
                        bool called = false;
                        if (method != nullptr) {
                            // 同名 Class method 槽决定调用约定：Object 字段中的
                            // 闭包覆盖方法后，仍以 local[0] = receiver 的方式调用。
                            ClosureObject* override_closure = callee.as_closure();
                            called = begin_closure_call(thread, base, base, override_closure,
                                static_cast<int>(explicit_count + 1));
                        } else {
                            // 不对应方法槽的函数字段仍是普通 callback，不注入 receiver。
                            called = begin_value_call(thread, base + 1, base, callee, static_cast<int>(explicit_count));
                        }
                        if (!called)
                            return;
                        refresh_active_function();
                        break;
                    }

                    if (method == nullptr) {
                        const Value* getter = dynamic_object_metamethod(receiver, MetaMethod::Get);
                        if (getter == nullptr) {
                            const std::string description =
                                instance == nullptr ? "object"
                                                    : "object " + host_string(instance->class_value->class_name);
                            error = "ip=" + std::to_string(ip) + ": " + description + " has no member '" +
                                    host_string(name) + "'";
                            return;
                        }

                        Value callee = Value::null();
                        const Value arguments[] = {receiver, name.as_value()};
                        if (!invoke_metamethod(*getter, MetaMethod::Get, "member get", arguments, 2, callee)) {
                            return;
                        }
                        if (!callee.is_function()) {
                            error = "ip=" + std::to_string(ip) + ": member '" + host_string(name) + "' is not callable";
                            return;
                        }
                        if (!begin_value_call(thread, base + 1, base, callee, static_cast<int>(explicit_count))) {
                            return;
                        }
                        refresh_active_function();
                        break;
                    }
                    const bool called =
                        begin_closure_call(thread, base, base, method, static_cast<int>(explicit_count + 1));
                    if (!called)
                        return;
                    refresh_active_function();
                    break;
                }
                if (receiver.is_class()) {
                    ClassObject* class_value = receiver.as_class();
                    Value callee = Value::null();
                    if (!class_value->find_class_member(name, callee)) {
                        error = "ip=" + std::to_string(ip) + ": class " + host_string(class_value->class_name) +
                                " has no member '" + host_string(name) + "'";
                        return;
                    }

                    if (!callee.is_function()) {
                        error = "ip=" + std::to_string(ip) + ": member '" + host_string(name) + "' is not callable";
                        return;
                    }
                    const bool called =
                        begin_value_call(thread, base + 1, base, callee, static_cast<int>(explicit_count));
                    if (!called)
                        return;
                    refresh_active_function();
                    break;
                }
                ClassObject* type = type_of(receiver);
                ClosureObject* method = type->find_method(name);
                if (method == nullptr) {
                    error = "ip=" + std::to_string(ip) + ": " + type_name(receiver.type) + " has no member '" +
                            host_string(name) + "'";
                    return;
                }

                if (!begin_closure_call(thread, base, base, method, static_cast<int>(explicit_count + 1))) {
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
                const Value& condition = stack._local(GET_A(ins));
                const char* err = nullptr;
                const Value boolean = bool_eval(condition, err);
                if (err != nullptr) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "ip=%d: %s", ip, err);
                    error = buf;
                    return;
                }
                const bool execute_jump = GET_OP(ins) == Op::TestTrue ? boolean.as_bool() : !boolean.as_bool();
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

                const ClassPrototype& prototype = classes[prototype_index];
                ClassObject* class_object = make_class(prototype.name);
                auto root = gc.root(class_object);
                for (const ClassMethodPrototype& method : prototype.methods) {
                    ClosureObject* closure = instantiate_closure(active_unit, method.function_prototype);
                    class_object->add_method(method.name, closure);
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
                                             ? constant_pool[static_cast<std::size_t>(GET_Bx(ins))]
                                             : stack._local(GET_B(ins));
                if (!name_value.is_string()) {
                    error = "ip=" + std::to_string(ip) + ": global name must be string";
                    return;
                }
                const StringValue name = StringValue::from_value(name_value);
                const Value* value = find_global_value(name);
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

            case Op::Halt:
                return;
        }
    }
}
} // namespace alang

#undef ALANG_STRINGIFY
#undef ALANG_STRINGIFY_DETAIL
