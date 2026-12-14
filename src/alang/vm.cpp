#include "alang/vm.h"

#include "alang/compiler.h"
#include "alang/loader.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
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

const Value* find_object_field(const Value& value, std::string_view name) {
    if (!value.is_instance()) {
        return nullptr;
    }
    const ObjectInstance* instance = value.as_instance();
    const Value* field = instance->find_field(name);
    return field != nullptr ? field : instance->class_value->find_field(name);
}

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

bool append_source_trace_frame(std::string& result, const CompiledUnit* unit, std::size_t function, int instruction) {
    SourceLocation location;
    if (!source_location(unit, function, instruction, location)) {
        return false;
    }
    result += "\n    ";
    result += location.source;
    result += ':';
    result += std::to_string(location.line);
    if (function == 0) {
        result += ": in chunk";
    } else {
        const StringValue& name = unit->function_prototypes[function].name;
        if (name.empty()) {
            result += ": in anonymous function #" + std::to_string(function);
        } else {
            result += ": in function '";
            result += name.view();
            result += '\'';
        }
    }
    return true;
}

void append_c_function_trace_frame(std::string& result, const ClosureObject* closure) {
    if (closure == nullptr || !closure->is_c_function()) {
        return;
    }
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "\n    [C]: in cfunction@0x%llx",
        static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(closure->c_function)));
    result += buffer;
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
        case ValueType::Bytes:
            std::snprintf(buffer, sizeof(buffer), "type=bytes [%zu bytes]", v.as_bytes()->data.size());
            return buffer;
        case ValueType::Class:
            return "type=class class " + host_string(v.as_class()->class_name);
        case ValueType::Object:
            return "type=object object of " + host_string(v.as_instance()->class_value->class_name);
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
        case ValueType::Bytes:
            std::snprintf(buffer, sizeof(buffer), "[%zu bytes]", value.as_bytes()->data.size());
            return buffer;
        case ValueType::Class:
            return "class " + host_string(value.as_class()->class_name);
        case ValueType::Object:
            return "object of " + host_string(value.as_instance()->class_value->class_name);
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
        case ValueType::Bytes:
            return Value(!value.as_bytes()->data.empty());
        case ValueType::Class:
        case ValueType::Object:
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

Value arith_eval(Op op, const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    if (!both_number_types(lhs.type, rhs.type)) {
        out_error = "arithmetic operand must be int or float";
        return Value::null();
    }

    const uint8_t operand_types = value_type_bits(lhs.type) | value_type_bits(rhs.type);
    if (operand_types != value_type_bits(ValueType::Float)) {
        const std::int64_t left = lhs.as_int();
        const std::int64_t right = rhs.as_int();
        switch (op) {
            case Op::Add:
                return Value(left + right);
            case Op::Sub:
                return Value(left - right);
            case Op::Mul:
                return Value(left * right);
            case Op::Div:
                if (right == 0) {
                    out_error = "division by zero";
                    return Value::null();
                }
                return Value(left / right);
            case Op::IDiv:
            case Op::Mod: {
                if (right == 0) {
                    out_error = "division by zero";
                    return Value::null();
                }
                if (left == std::numeric_limits<std::int64_t>::min() && right == -1) {
                    out_error = "integer division overflow";
                    return Value::null();
                }
                std::int64_t quotient = left / right;
                const std::int64_t remainder = left % right;
                if (remainder != 0 && ((remainder < 0) != (right < 0))) {
                    --quotient;
                }
                return op == Op::IDiv ? Value(quotient) : Value(left - quotient * right);
            }
            default:
                out_error = "unknown arithmetic operator";
                return Value::null();
        }
    }

    const bool lf = lhs.is_float();
    const bool rf = rhs.is_float();
    const double left = lf ? lhs.as_float() : static_cast<double>(lhs.as_int());
    const double right = rf ? rhs.as_float() : static_cast<double>(rhs.as_int());
    switch (op) {
        case Op::Add:
            return Value(left + right);
        case Op::Sub:
            return Value(left - right);
        case Op::Mul:
            return Value(left * right);
        case Op::Div:
            if (right == 0.0) {
                out_error = "division by zero";
                return Value::null();
            }
            return Value(left / right);
        case Op::IDiv:
        case Op::Mod: {
            if (right == 0.0) {
                out_error = "division by zero";
                return Value::null();
            }
            const double quotient = std::floor(left / right);
            return op == Op::IDiv ? Value(quotient) : Value(left - quotient * right);
        }
        default:
            out_error = "unknown arithmetic operator";
            return Value::null();
    }
}

Value bit_eval(Op op, const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    if (!lhs.is_int() || !rhs.is_int()) {
        out_error = "bitwise operand must be int";
        return Value::null();
    }
    const std::int64_t left = lhs.as_int();
    const std::int64_t right = rhs.as_int();
    switch (op) {
        case Op::BitAnd:
            return Value(left & right);
        case Op::BitOr:
            return Value(left | right);
        case Op::BitXor:
            return Value(left ^ right);
        case Op::Shl:
        case Op::Shr:
            if (right < 0 || right >= 64) {
                out_error = "shift count must be between 0 and 63";
                return Value::null();
            }
            return op == Op::Shl ? Value(left << right) : Value(left >> right);
        default:
            out_error = "unknown bitwise operator";
            return Value::null();
    }
}

Value unary_eval(Op op, const Value& operand, const char*& out_error) {
    out_error = nullptr;
    switch (op) {
        case Op::Positive:
            if (operand.is_int())
                return Value(operand.as_int());
            if (operand.is_float())
                return Value(operand.as_float());
            out_error = "unary + operand must be int or float";
            break;
        case Op::Negative:
            if (operand.is_int()) {
                if (operand.as_int() == std::numeric_limits<std::int64_t>::min()) {
                    out_error = "integer negation overflow";
                    break;
                }
                return Value(-operand.as_int());
            }
            if (operand.is_float())
                return Value(-operand.as_float());
            out_error = "unary - operand must be int or float";
            break;
        case Op::BitNot:
            if (operand.is_int())
                return Value(~operand.as_int());
            out_error = "unary ~ operand must be int";
            break;
        case Op::Not: {
            Value boolean = bool_eval(operand, out_error);
            return out_error == nullptr ? Value(!boolean.as_bool()) : Value::null();
        }
        default:
            out_error = "unknown unary operator";
            break;
    }
    return Value::null();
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

Value cmp_eval(Op op, const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    const bool numeric = both_number_types(lhs.type, rhs.type);
    if (op == Op::Eq || op == Op::Ne) {
        bool equal = false;
        if (numeric) {
            equal = compare_numeric(lhs, rhs) == NumericOrder::Equal;
        } else if (lhs.is_string() && rhs.is_string()) {
            equal = lhs.as_string_view() == rhs.as_string_view();
        } else if (lhs.type == rhs.type) {
            switch (lhs.type) {
                case ValueType::Null:
                    equal = true;
                    break;
                case ValueType::Bool:
                    equal = lhs.as_bool() == rhs.as_bool();
                    break;
                case ValueType::Function:
                case ValueType::CFunction:
                    equal = lhs.as_closure() == rhs.as_closure();
                    break;
                case ValueType::Bytes:
                case ValueType::Class:
                case ValueType::Object:
                    equal = lhs.as_object() == rhs.as_object();
                    break;
                case ValueType::Int:
                case ValueType::Float:
                    break;
                case ValueType::ShortString:
                case ValueType::String:
                    break; // 已由上面的统一字符串分支处理
            }
        }
        return Value(op == Op::Eq ? equal : !equal);
    }

    bool result = false;
    if (numeric) {
        const NumericOrder order = compare_numeric(lhs, rhs);
        switch (op) {
            case Op::Lt:
                result = order == NumericOrder::Less;
                break;
            case Op::Le:
                result = order == NumericOrder::Less || order == NumericOrder::Equal;
                break;
            case Op::Gt:
                result = order == NumericOrder::Greater;
                break;
            case Op::Ge:
                result = order == NumericOrder::Greater || order == NumericOrder::Equal;
                break;
            default:
                out_error = "unknown comparison operator";
                return Value::null();
        }
    } else if (lhs.is_string() && rhs.is_string()) {
        const std::string_view left = lhs.as_string_view();
        const std::string_view right = rhs.as_string_view();
        switch (op) {
            case Op::Lt:
                result = left < right;
                break;
            case Op::Le:
                result = left <= right;
                break;
            case Op::Gt:
                result = left > right;
                break;
            case Op::Ge:
                result = left >= right;
                break;
            default:
                out_error = "unknown comparison operator";
                return Value::null();
        }
    } else {
        out_error = "comparison operands must both be numeric or string";
        return Value::null();
    }
    return Value(result);
}

int builtin_print(VM& vm) {
    const Value& argument = vm.current_thread()->stack.local(0);
    const std::string text = print_text(argument);
    std::cout.write(text.data(), static_cast<std::streamsize>(text.size()));
    std::cout.put('\n');
    return 0;
}

const char* op_name(Op op) {
    switch (op) {
        case Op::Move:
            return "Move";
        case Op::LoadConst:
            return "LoadConst";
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
        case Op::Concat:
            return "Concat";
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
        case Op::SetMember:
            return "SetMember";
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
        case Op::GetUpvalue:
            return "GetUpvalue";
        case Op::SetUpvalue:
            return "SetUpvalue";
        case Op::CloseUpvalues:
            return "CloseUpvalues";
        case Op::GetGlobal:
            return "GetGlobal";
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

    std::fprintf(output, "\n=== P%zu member sites (%zu) ===\n", function, prototype.member_sites.size());
    for (std::size_t i = 0; i < prototype.member_sites.size(); ++i) {
        const MemberSite& site = prototype.member_sites[i];
        std::fprintf(output, "M%-3zu name=%s arguments=%zu\n", i, site.name.c_str(), site.argument_count);
    }

    std::fprintf(output, "\n=== P%zu global references (%zu) ===\n", function, prototype.global_names.size());
    for (std::size_t i = 0; i < prototype.global_names.size(); ++i) {
        std::fprintf(output, "G%-3zu name=%s\n", i, prototype.global_names[i].c_str());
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
        std::fprintf(output, "%04zu  %08X  line=%-5u %-13s ", pc, static_cast<unsigned>(instruction), line,
            op_name(op));

        switch (op) {
            case Op::Move:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::LoadConst:
                std::fprintf(output, "r%d, K%d", a, bx);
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
            case Op::Concat:
            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge:
                std::fprintf(output, "r%d, r%d, r%d", a, b, c);
                break;
            case Op::Positive:
            case Op::Negative:
            case Op::BitNot:
            case Op::Not:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::GetMember:
            case Op::SetMember:
                std::fprintf(output, "r%d, r%d, M%d", a, b, c);
                break;
            case Op::CallMember:
            case Op::CallMemberVararg:
                std::fprintf(output, "base=r%d, receiver=r%d, M%d", a, b, c);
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
                std::fprintf(output, "r%d, G%d", a, bx);
                break;
            case Op::GetVararg:
                std::fprintf(output, "r%d, vararg[%d]", a, b);
                break;
            case Op::Call:
                std::fprintf(output, "nargs=%d, target=%d", a, bx);
                break;
            case Op::CallValue:
            case Op::CallValueVararg:
                std::fprintf(output, "base=r%d, function=r%d, nargs=%d", a, b, c);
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
            std::fprintf(output, " [%s:%u]", upvalue.from_local ? "local" : "upvalue",
                static_cast<unsigned>(upvalue.index));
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
        const std::string value = value_text(global.second);
        std::fprintf(output, "%s = %s\n", global.first.c_str(), value.c_str());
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
        for (const Value& constant : prototype.constants) {
            collector.mark(constant);
        }
        for (const MemberSite& site : prototype.member_sites) {
            collector.mark(site.name);
        }
        for (const StringValue& name : prototype.global_names) {
            collector.mark(name);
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
      class_prototypes(host_unit->class_prototypes), member_sites(host_unit->function_prototypes.front().member_sites),
      global_names(host_unit->function_prototypes.front().global_names) {
    const StringValue thread_class_name = make_string_value(THREAD_GLOBAL_NAME);
    auto thread_class_name_root = gc.root(thread_class_name.as_value());
    thread_class = gc.allocate<ClassObject>(thread_class_name, false);
    main_thread = gc.allocate<Thread>(this, thread_class, nullptr, ThreadState::Running);
    active_thread = main_thread;
    define_global(VERSION_GLOBAL_NAME, make_string(version_string()));
    define_global(PRINT_GLOBAL_NAME, make_c_function(builtin_print, 1));
    register_loaders(*this);
    register_thread(*this);
}

VM::~VM() = default;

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
        throw ParseError(source_name, error.line(), error.column(), error.message());
    }
}

int VM::loadfile(std::string_view filename) {
    std::ifstream input{std::string(filename), std::ios::binary};
    if (!input) {
        throw std::runtime_error("cannot open file '" + std::string(filename) + "'");
    }
    const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    return loadstring(source, filename);
}

std::string VM::format_runtime_error(const Thread& thread, std::string_view message) const {
    if (message.find("\nstack traceback:") != std::string_view::npos) {
        return std::string(message);
    }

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

    std::string trace;
    append_c_function_trace_frame(trace, thread.current_closure);
    bool has_source_frame = append_source_trace_frame(trace, thread.current_unit, thread.current_function, instruction);
    for (auto frame = thread.call_stack.rbegin(); frame != thread.call_stack.rend(); ++frame) {
        append_c_function_trace_frame(trace, frame->old_closure);
        has_source_frame = append_source_trace_frame(trace, frame->old_unit, frame->old_function, frame->ret_ip - 1) ||
                           has_source_frame;
    }

    if (!has_source_frame) {
        return std::string(message);
    }

    std::string result;
    SourceLocation error_location;
    if (source_location(thread.current_unit, thread.current_function, instruction, error_location)) {
        result = std::string(error_location.source) + ":" + std::to_string(error_location.line) + ": ";
    }
    result += message;
    result += "\nstack traceback:";
    result += trace;
    return result;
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

ClosureObject* VM::instantiate_closure(CompiledUnit* unit, std::size_t function, const char* kind) {
    ErrorSink error(*active_thread);
    int& ip = active_thread->ip;
    Stack& stack = active_thread->stack;
    ClosureObject*& current_closure = active_thread->current_closure;
    if (unit == nullptr || function >= unit->function_prototypes.size()) {
        error = "ip=" + std::to_string(ip) + ": invalid " + kind + " prototype";
        return nullptr;
    }
    const FunctionPrototype& prototype = unit->function_prototypes[function];
    if (prototype.entry >= prototype.code.size()) {
        error = "ip=" + std::to_string(ip) + ": invalid " + kind + " entry";
        return nullptr;
    }

    const std::size_t upvalue_count = prototype.upvalues.size();
    ClosureObject* closure = allocate_extra<ClosureObject>(ClosureObject::extra_size(upvalue_count), unit, function,
        prototype.entry, prototype.arity, prototype.variadic, upvalue_count);
    auto root = gc.root(closure);
    for (std::size_t i = 0; i < upvalue_count; ++i) {
        const UpvalueDescriptor& descriptor = prototype.upvalues[i];
        UpvalueObject* upvalue = nullptr;
        if (descriptor.from_local) {
            upvalue = capture_upvalue(static_cast<std::size_t>(stack.fp) + descriptor.index);
        } else if (current_closure != nullptr && descriptor.index < current_closure->upvalue_count) {
            upvalue = current_closure->upvalues[descriptor.index];
        } else {
            error = "ip=" + std::to_string(ip) + ": invalid " + kind + " upvalue descriptor";
            return nullptr;
        }
        closure->set_upvalue(i, upvalue);
    }
    return closure;
}

bool VM::begin_code_call(Thread& thread, int base, int return_slot, int nargs, ClosureObject* closure,
    const char* kind) {
    auto& call_stack = thread.call_stack;
    ErrorSink error(thread);
    int& ip = thread.ip;
    Stack& stack = thread.stack;
    CompiledUnit*& current_unit = thread.current_unit;
    std::size_t& current_function = thread.current_function;
    ClosureObject*& current_closure = thread.current_closure;
    std::size_t& argument_count = thread.argument_count;
    auto& varargs = thread.varargs;
    assert(closure != nullptr && closure->is_bytecode());
    if (closure->unit == nullptr || closure->function >= closure->unit->function_prototypes.size()) {
        error = "ip=" + std::to_string(ip) + ": invalid " + kind + " prototype";
        return false;
    }
    const FunctionPrototype& prototype = closure->unit->function_prototypes[closure->function];
    if (closure->entry >= prototype.code.size()) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "ip=%d: invalid %s entry", ip, kind);
        error = buf;
        return false;
    }
    const std::size_t arity = closure->arity;

    // current_closure 移入 FrameInfo；两者都会由 GC 作为根扫描。
    // 普通函数和 Class 方法共用 ClosureObject。
    const int caller_fp = stack.fp;
    const int frame_base = caller_fp + base;
    const std::size_t declared_stack_size = prototype.stack_size;
    if (declared_stack_size > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        error = "ip=" + std::to_string(ip) + ": function stack is too large";
        return false;
    }
    const int frame_slots = std::max(nargs, static_cast<int>(declared_stack_size));
    if (frame_base < 0 || frame_slots < 0 || frame_base > std::numeric_limits<int>::max() - frame_slots) {
        error = "ip=" + std::to_string(ip) + ": function stack is too large";
        return false;
    }
    // Reserve the complete register window once. Slots become part of top only
    // when an instruction writes them, so GC never observes uninitialized Values.
    stack.reserve(frame_base + frame_slots);
    std::vector<Value> next_varargs;
    if (closure != nullptr && closure->variadic) {
        const int first_vararg = std::min<int>(nargs, static_cast<int>(arity));
        next_varargs.reserve(static_cast<std::size_t>(nargs - first_vararg));
        for (int i = first_vararg; i < nargs; ++i) {
            next_varargs.push_back(stack.at(frame_base + i));
        }
    }
    for (std::size_t i = static_cast<std::size_t>(nargs); i < arity; ++i) {
        stack.set_at(frame_base + static_cast<int>(i), Value::null());
    }
    call_stack.push_back({ip + 1, caller_fp, caller_fp + return_slot, current_closure, argument_count,
        std::move(varargs), current_unit, current_function});
    stack.fp = frame_base;
    current_closure = closure;
    current_unit = closure->unit;
    current_function = closure->function;
    argument_count = static_cast<std::size_t>(nargs);
    varargs = std::move(next_varargs);
    ip = static_cast<int>(closure->entry);
    return true;
}

bool VM::begin_c_function_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs) {
    ErrorSink error(thread);
    int& ip = thread.ip;
    Stack& stack = thread.stack;
    ClosureObject*& current_closure = thread.current_closure;
    std::size_t& argument_count = thread.argument_count;
    assert(closure != nullptr && closure->is_c_function());

    const int caller_fp = stack.fp;
    const int caller_ip = ip;
    const int original_stack_size = stack.size();
    ClosureObject* caller_closure = current_closure;
    const std::size_t caller_argument_count = argument_count;
    const int frame_base = caller_fp + base;
    for (std::size_t i = static_cast<std::size_t>(nargs); i < closure->arity; ++i) {
        stack.set_at(frame_base + static_cast<int>(i), Value::null());
    }
    stack.fp = frame_base;
    current_closure = closure;
    argument_count = static_cast<std::size_t>(nargs);

    int result_count = 0;
    try {
        result_count = closure->c_function(*this);
    } catch (...) {
        stack.truncate(original_stack_size);
        stack.fp = caller_fp;
        current_closure = caller_closure;
        argument_count = caller_argument_count;
        throw;
    }

    if (!error.empty()) {
        stack.truncate(original_stack_size);
        stack.fp = caller_fp;
        current_closure = caller_closure;
        argument_count = caller_argument_count;
        return false;
    }
    if (result_count < 0 || result_count > stack.size() - stack.fp) {
        error = "ip=" + std::to_string(caller_ip) + ": C function returned an invalid result count";
        stack.truncate(original_stack_size);
        stack.fp = caller_fp;
        current_closure = caller_closure;
        argument_count = caller_argument_count;
        return false;
    }

    const int absolute_return_slot = caller_fp + return_slot;
    move_stack_values(thread, frame_base, absolute_return_slot, result_count);
    stack.truncate(absolute_return_slot + result_count);
    stack.fp = caller_fp;
    current_closure = caller_closure;
    argument_count = caller_argument_count;
    ip = caller_ip + 1;
    return true;
}

bool VM::begin_closure_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs,
    const char* kind) {
    assert(closure != nullptr);
    if (closure->is_c_function()) {
        return begin_c_function_call(thread, base, return_slot, closure, nargs);
    }
    return begin_code_call(thread, base, return_slot, nargs, closure, kind);
}

bool VM::begin_value_call(Thread& thread, int base, int return_slot, const Value& callee, int nargs, const char* kind) {
    ErrorSink error(thread);
    int& ip = thread.ip;
    if (callee.is_function()) {
        return begin_closure_call(thread, base, return_slot, callee.as_closure(), nargs, kind);
    }

    if (callee.is_instance()) {
        const Value receiver = callee;
        ObjectInstance* instance = receiver.as_instance();
        const Value* field = instance->find_field(CALL_METAMETHOD_NAME);
        if (field == nullptr) {
            field = instance->class_value->find_field(CALL_METAMETHOD_NAME);
        }
        if (field != nullptr) {
            const Value call_target = *field;
            if (!call_target.is_function()) {
                error = "ip=" + std::to_string(ip) + ": '__call' field must be function";
                return false;
            }

            Stack& stack = thread.stack;
            for (int i = nargs; i > 0; --i) {
                stack.set_local(base + i, stack.local(base + i - 1));
            }
            stack.set_local(base, receiver);
            return begin_closure_call(thread, base, return_slot, call_target.as_closure(), nargs + 1,
                CALL_METAMETHOD_NAME);
        }
    }

    char buf[128];
    std::snprintf(buf, sizeof(buf), "ip=%d: call target must be function", ip);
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
    auto& call_stack = thread.call_stack;
    int& ip = thread.ip;
    Stack& stack = thread.stack;
    CompiledUnit*& current_unit = thread.current_unit;
    std::size_t& current_function = thread.current_function;
    ClosureObject*& current_closure = thread.current_closure;
    std::size_t& argument_count = thread.argument_count;
    auto& varargs = thread.varargs;
    const int source_start = stack.fp + source;
    FrameInfo frame = std::move(call_stack.back());
    move_stack_values(thread, source_start, frame.return_slot, count);
    stack.truncate(frame.return_slot + count);

    call_stack.pop_back();
    stack.fp = frame.old_fp;
    current_closure = frame.old_closure;
    current_unit = frame.old_unit;
    current_function = frame.old_function;
    argument_count = frame.old_argument_count;
    varargs = std::move(frame.old_varargs);
    ip = frame.ret_ip;
}

void VM::finish_code_vararg_return(Thread& thread, int source, int fixed_count) {
    auto& call_stack = thread.call_stack;
    int& ip = thread.ip;
    Stack& stack = thread.stack;
    CompiledUnit*& current_unit = thread.current_unit;
    std::size_t& current_function = thread.current_function;
    ClosureObject*& current_closure = thread.current_closure;
    std::size_t& argument_count = thread.argument_count;
    auto& varargs = thread.varargs;
    const int source_start = stack.fp + source;
    FrameInfo frame = std::move(call_stack.back());
    move_stack_values(thread, source_start, frame.return_slot, fixed_count);
    for (std::size_t i = 0; i < varargs.size(); ++i) {
        stack.set_at(frame.return_slot + fixed_count + static_cast<int>(i), varargs[i]);
    }
    const int result_count = fixed_count + static_cast<int>(varargs.size());
    stack.truncate(frame.return_slot + result_count);

    call_stack.pop_back();
    stack.fp = frame.old_fp;
    current_closure = frame.old_closure;
    current_unit = frame.old_unit;
    current_function = frame.old_function;
    argument_count = frame.old_argument_count;
    varargs = std::move(frame.old_varargs);
    ip = frame.ret_ip;
}

void VM::unwind_calls(std::size_t call_depth) {
    auto& call_stack = active_thread->call_stack;
    int& ip = active_thread->ip;
    Stack& stack = active_thread->stack;
    CompiledUnit*& current_unit = active_thread->current_unit;
    std::size_t& current_function = active_thread->current_function;
    ClosureObject*& current_closure = active_thread->current_closure;
    std::size_t& argument_count = active_thread->argument_count;
    auto& varargs = active_thread->varargs;
    while (call_stack.size() > call_depth) {
        const int frame_base = stack.fp;
        FrameInfo frame = std::move(call_stack.back());
        // 唯一不由 CloseUpvalues 字节码触发的关闭路径：运行时错误会直接丢弃调用帧，
        // 因而必须在异常展开期间强制关闭仍指向该帧的 open upvalue。
        close_upvalues(static_cast<std::size_t>(frame_base));
        call_stack.pop_back();
        stack.fp = frame.old_fp;
        current_closure = frame.old_closure;
        current_unit = frame.old_unit;
        current_function = frame.old_function;
        argument_count = frame.old_argument_count;
        varargs = std::move(frame.old_varargs);
        ip = frame.ret_ip;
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
    ClosureObject*& current_closure = active_thread->current_closure;
    std::size_t& argument_count = active_thread->argument_count;
    auto& varargs = active_thread->varargs;
    if (!call_stack.empty() || current_closure != nullptr || argument_count != 0 || !varargs.empty() || stack.fp != 0) {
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
    if (error.empty() && (!call_stack.empty() || current_closure != nullptr || argument_count != 0 ||
                             !varargs.empty() || stack.fp != 0)) {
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
    ClosureObject*& current_closure = active_thread->current_closure;
    result_count = 0;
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

bool VM::invoke_metamethod(const Value& callable, const char* metamethod_name, std::string_view operation_kind,
    const Value* arguments, int argument_count, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;

    if (!callable.is_function()) {
        error = "ip=" + std::to_string(caller_ip) + ": '" + metamethod_name + "' field must be function";
        return false;
    }

    Stack& stack = thread.stack;
    const int call_slot = stack.size();
    stack.reserve(stack.size() + argument_count + 1);
    stack.push(callable);
    for (int index = 0; index < argument_count; ++index) {
        stack.push(arguments[index]);
    }
    const std::size_t call_depth = thread.call_stack.size();
    const int relative_function = call_slot - stack.fp;
    if (!begin_value_call(thread, relative_function + 1, relative_function, callable, argument_count,
            metamethod_name)) {
        stack.truncate(call_slot);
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
        stack.truncate(call_slot);
        thread.ip = caller_ip;
        return false;
    }
    if (thread.call_stack.size() != call_depth) {
        error = "ip=" + std::to_string(caller_ip) + ": " + std::string(operation_kind) +
                " metamethod ended without returning";
        unwind_calls(call_depth);
        stack.truncate(call_slot);
        thread.ip = caller_ip;
        return false;
    }

    const int result_count = stack.size() - call_slot;
    result = result_count == 0 ? Value::null() : stack.at(call_slot);
    stack.truncate(call_slot);
    thread.ip = caller_ip;
    return true;
}

bool VM::invoke_binary_metamethod(const char* metamethod_name, std::string_view operation_kind, const Value& lhs,
    const Value& rhs, Value& result, bool& found) {
    const Value* metamethod = find_object_field(lhs, metamethod_name);
    if (metamethod == nullptr) {
        metamethod = find_object_field(rhs, metamethod_name);
    }
    if (metamethod == nullptr) {
        found = false;
        return true;
    }

    found = true;
    const Value callable = *metamethod;
    const Value arguments[] = {lhs, rhs};
    return invoke_metamethod(callable, metamethod_name, operation_kind, arguments, 2, result);
}

bool VM::invoke_unary_metamethod(const char* metamethod_name, std::string_view operation_kind, const Value& operand,
    Value& result, bool& found) {
    const Value* metamethod = find_object_field(operand, metamethod_name);
    if (metamethod == nullptr) {
        found = false;
        return true;
    }

    found = true;
    const Value callable = *metamethod;
    const Value arguments[] = {operand};
    return invoke_metamethod(callable, metamethod_name, operation_kind, arguments, 1, result);
}

bool VM::arithmetic(Op op, const Value& lhs, const Value& rhs, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;
    const Value left = lhs;
    const Value right = rhs;

    const auto arithmetic_builtin = [&]() {
        const char* arithmetic_error = nullptr;
        result = arith_eval(op, left, right, arithmetic_error);
        if (arithmetic_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + arithmetic_error;
            return false;
        }
        return true;
    };

    if (both_number_types(left.type, right.type)) {
        return arithmetic_builtin();
    }

    const char* metamethod_name = nullptr;
    switch (op) {
        case Op::Add:
            metamethod_name = ADD_METAMETHOD_NAME;
            break;
        case Op::Sub:
            metamethod_name = SUBTRACT_METAMETHOD_NAME;
            break;
        case Op::Mul:
            metamethod_name = MULTIPLY_METAMETHOD_NAME;
            break;
        case Op::Div:
            metamethod_name = DIVIDE_METAMETHOD_NAME;
            break;
        case Op::IDiv:
            metamethod_name = INTEGER_DIVIDE_METAMETHOD_NAME;
            break;
        case Op::Mod:
            metamethod_name = MODULO_METAMETHOD_NAME;
            break;
        default:
            error = "ip=" + std::to_string(caller_ip) + ": unknown arithmetic operator";
            return false;
    }

    if (!left.is_instance() && !right.is_instance()) {
        return arithmetic_builtin();
    }

    bool found = false;
    if (!invoke_binary_metamethod(metamethod_name, "arithmetic", left, right, result, found)) {
        return false;
    }
    return found ? true : arithmetic_builtin();
}

bool VM::bitwise(Op op, const Value& lhs, const Value& rhs, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;
    const Value left = lhs;
    const Value right = rhs;

    const auto bitwise_builtin = [&]() {
        const char* bitwise_error = nullptr;
        result = bit_eval(op, left, right, bitwise_error);
        if (bitwise_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + bitwise_error;
            return false;
        }
        return true;
    };

    if (left.is_int() && right.is_int()) {
        return bitwise_builtin();
    }

    const char* metamethod_name = nullptr;
    switch (op) {
        case Op::BitAnd:
            metamethod_name = BIT_AND_METAMETHOD_NAME;
            break;
        case Op::BitOr:
            metamethod_name = BIT_OR_METAMETHOD_NAME;
            break;
        case Op::BitXor:
            metamethod_name = BIT_XOR_METAMETHOD_NAME;
            break;
        case Op::Shl:
            metamethod_name = SHIFT_LEFT_METAMETHOD_NAME;
            break;
        case Op::Shr:
            metamethod_name = SHIFT_RIGHT_METAMETHOD_NAME;
            break;
        default:
            error = "ip=" + std::to_string(caller_ip) + ": unknown bitwise operator";
            return false;
    }

    if (!left.is_instance() && !right.is_instance()) {
        return bitwise_builtin();
    }

    bool found = false;
    if (!invoke_binary_metamethod(metamethod_name, "bitwise", left, right, result, found)) {
        return false;
    }
    return found ? true : bitwise_builtin();
}

bool VM::unary(Op op, const Value& operand, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;
    const Value value = operand;

    const auto unary_builtin = [&]() {
        const char* unary_error = nullptr;
        result = unary_eval(op, value, unary_error);
        if (unary_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + unary_error;
            return false;
        }
        return true;
    };

    if ((op == Op::Positive || op == Op::Negative) && is_number_type(value.type)) {
        return unary_builtin();
    }
    if (op == Op::BitNot && value.is_int()) {
        return unary_builtin();
    }
    if (op == Op::Not && !value.is_instance()) {
        return unary_builtin();
    }

    const char* metamethod_name = nullptr;
    switch (op) {
        case Op::Positive:
            metamethod_name = POSITIVE_METAMETHOD_NAME;
            break;
        case Op::Negative:
            metamethod_name = NEGATIVE_METAMETHOD_NAME;
            break;
        case Op::BitNot:
            metamethod_name = BIT_NOT_METAMETHOD_NAME;
            break;
        case Op::Not:
            metamethod_name = NOT_METAMETHOD_NAME;
            break;
        default:
            error = "ip=" + std::to_string(caller_ip) + ": unknown unary operator";
            return false;
    }

    if (!value.is_instance()) {
        return unary_builtin();
    }

    bool found = false;
    if (!invoke_unary_metamethod(metamethod_name, "unary", value, result, found)) {
        return false;
    }
    if (!found) {
        return unary_builtin();
    }
    if (op != Op::Not) {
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

bool VM::compare(Op op, const Value& lhs, const Value& rhs, Value& result) {
    Thread& thread = *active_thread;
    ErrorSink error(thread);
    const int caller_ip = thread.ip;

    const auto compare_builtin = [&]() {
        const char* comparison_error = nullptr;
        result = cmp_eval(op, lhs, rhs, comparison_error);
        if (comparison_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": " + comparison_error;
            return false;
        }
        return true;
    };

    if (!lhs.is_instance() && !rhs.is_instance()) {
        return compare_builtin();
    }

    const char* metamethod_name = nullptr;
    bool swap_operands = false;
    bool negate_result = false;
    switch (op) {
        case Op::Eq:
            metamethod_name = EQUAL_METAMETHOD_NAME;
            break;
        case Op::Ne:
            metamethod_name = EQUAL_METAMETHOD_NAME;
            negate_result = true;
            break;
        case Op::Lt:
            metamethod_name = LESS_METAMETHOD_NAME;
            break;
        case Op::Le:
            metamethod_name = LESS_EQUAL_METAMETHOD_NAME;
            break;
        case Op::Gt:
            metamethod_name = LESS_METAMETHOD_NAME;
            swap_operands = true;
            break;
        case Op::Ge:
            metamethod_name = LESS_EQUAL_METAMETHOD_NAME;
            swap_operands = true;
            break;
        default:
            error = "ip=" + std::to_string(caller_ip) + ": unknown comparison operator";
            return false;
    }

    const Value meta_left = swap_operands ? rhs : lhs;
    const Value meta_right = swap_operands ? lhs : rhs;
    Value metamethod_result = Value::null();
    bool found = false;
    if (!invoke_binary_metamethod(metamethod_name, "comparison", meta_left, meta_right, metamethod_result, found)) {
        return false;
    }
    if (found) {
        const char* conversion_error = nullptr;
        result = bool_eval(metamethod_result, conversion_error);
        if (conversion_error != nullptr) {
            error = "ip=" + std::to_string(caller_ip) + ": comparison metamethod result " + conversion_error;
            return false;
        }
        if (negate_result) {
            result = Value(!result.as_bool());
        }
        return true;
    }

    return compare_builtin();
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
            if (begin_closure_call(*thread, 0, 0, entry, nargs, "thread entry") && entry->is_bytecode()) {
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
                result_count += static_cast<int>(thread->varargs.size());
            }
            succeeded = true;
        } else if (thread->call_stack.empty() && thread->current_closure == nullptr && thread->argument_count == 0 &&
                   thread->varargs.empty() && thread->stack.fp == 0) {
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
                    for (const Value& result : thread->varargs) {
                        caller->stack.push(result);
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
    CompiledUnit*& current_unit = active_thread->current_unit;
    std::size_t& current_function = active_thread->current_function;
    if (current_unit == nullptr) {
        current_unit = host_unit;
        current_function = 0;
    }
    run_until(std::numeric_limits<std::size_t>::max());
}

void VM::run_until(std::size_t call_depth) {
    Thread& thread = *active_thread;
    const ExecutionScope execution(thread);
    auto& call_stack = active_thread->call_stack;
    ErrorSink error(*active_thread);
    int& ip = active_thread->ip;
    Stack& stack = active_thread->stack;
    CompiledUnit*& current_unit = active_thread->current_unit;
    std::size_t& current_function = active_thread->current_function;
    ClosureObject*& current_closure = active_thread->current_closure;
    std::size_t& argument_count = active_thread->argument_count;
    auto& varargs = active_thread->varargs;
    if (call_depth != std::numeric_limits<std::size_t>::max() && call_stack.size() <= call_depth) {
        return;
    }
    if (current_unit == nullptr || current_function >= current_unit->function_prototypes.size()) {
        error = "ip=" + std::to_string(ip) + ": no active compiled function";
        return;
    }
    CompiledUnit* active_unit = current_unit;
    std::size_t active_function_index = current_function;
    FunctionPrototype* active_prototype = &active_unit->function_prototypes[active_function_index];
    if (active_prototype->stack_size > static_cast<std::size_t>(std::numeric_limits<int>::max() - stack.fp)) {
        error = "function stack is too large";
        return;
    }
    stack.reserve(stack.fp + static_cast<int>(active_prototype->stack_size));
    const auto refresh_active_function = [&]() {
        if (current_unit == active_unit && current_function == active_function_index) {
            return;
        }
        if (current_unit == nullptr) {
            return;
        }
        active_unit = current_unit;
        active_function_index = current_function;
        active_prototype = &active_unit->function_prototypes[active_function_index];
    };
    while (true) {
        if (call_depth != std::numeric_limits<std::size_t>::max() && call_stack.size() <= call_depth) {
            return;
        }
        FunctionPrototype& active_function = *active_prototype;
        if (ip < 0 || static_cast<std::size_t>(ip) >= active_function.code.size()) {
            return;
        }
        const std::vector<Value>& constant_pool = active_function.constants;
        const std::vector<MemberSite>& member_pool = active_function.member_sites;
        const std::vector<StringValue>& global_pool = active_function.global_names;
        const std::deque<FunctionPrototype>& functions = active_unit->function_prototypes;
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

            case Op::Add:
            case Op::Sub:
            case Op::Mul:
            case Op::Div:
            case Op::IDiv:
            case Op::Mod: {
                const int a = GET_A(ins);
                const int b = GET_B(ins);
                const int c = GET_C(ins);
                const Value left = stack._local(b);
                const Value right = stack._local(c);
                Value result = Value::null();
                if (!arithmetic(GET_OP(ins), left, right, result)) {
                    return;
                }
                stack._set_local(a, result);
                ++ip;
                break;
            }

            case Op::BitAnd:
            case Op::BitOr:
            case Op::BitXor:
            case Op::Shl:
            case Op::Shr: {
                const int a = GET_A(ins);
                const int b = GET_B(ins);
                const int c = GET_C(ins);
                const Value left = stack._local(b);
                const Value right = stack._local(c);
                Value result = Value::null();
                if (!bitwise(GET_OP(ins), left, right, result)) {
                    return;
                }
                stack._set_local(a, result);
                ++ip;
                break;
            }

            case Op::Concat: {
                const int a = GET_A(ins);
                const Value& left = stack._local(GET_B(ins));
                const Value& right = stack._local(GET_C(ins));
                if (!left.is_string() || !right.is_string()) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "ip=%d: concatenation operand must be string", ip);
                    error = buf;
                    return;
                }
                std::string joined;
                joined.reserve(left.as_string_view().size() + right.as_string_view().size());
                joined.append(left.as_string_view());
                joined.append(right.as_string_view());
                Value result = make_string(joined);
                stack._set_local(a, result);
                ++ip;
                break;
            }

            case Op::Positive:
            case Op::Negative:
            case Op::BitNot:
            case Op::Not: {
                const int a = GET_A(ins);
                const int b = GET_B(ins);
                const Value operand = stack._local(b);
                Value result = Value::null();
                if (!unary(GET_OP(ins), operand, result)) {
                    return;
                }
                stack._set_local(a, result);
                ++ip;
                break;
            }

            case Op::GetMember: {
                const int destination = GET_A(ins);
                const int receiver_index = GET_B(ins);
                const int site_index = GET_C(ins);
                if (static_cast<std::size_t>(site_index) >= member_pool.size()) {
                    error = "ip=" + std::to_string(ip) + ": invalid member access site";
                    return;
                }

                const Value& receiver = stack._local(receiver_index);
                const MemberSite& site = member_pool[site_index];
                if (receiver.is_instance()) {
                    const ObjectInstance* instance = receiver.as_instance();
                    const Value* field = instance->find_field(site.name);
                    if (field != nullptr) {
                        stack._set_local(destination, *field);
                        ++ip;
                        break;
                    }
                    if (instance->find_method(site.name) != nullptr) {
                        error = "ip=" + std::to_string(ip) + ": member '" + host_string(site.name) +
                                "' is a method and must be called";
                        return;
                    }
                    error = "ip=" + std::to_string(ip) + ": object " + host_string(instance->class_value->class_name) +
                            " has no member '" + host_string(site.name) + "'";
                    return;
                }
                if (receiver.is_class()) {
                    const ClassObject* class_value = receiver.as_class();
                    Value member = Value::null();
                    if (class_value->find_class_member(site.name, member)) {
                        stack._set_local(destination, member);
                        ++ip;
                        break;
                    }
                    error = "ip=" + std::to_string(ip) + ": class " + host_string(class_value->class_name) +
                            " has no member '" + host_string(site.name) + "'";
                    return;
                }
                const MemberDefinition& definition = resolve_members(receiver.type);
                const FieldDefinition* field = find_field(definition, site.name.view());
                if (field == nullptr) {
                    if (find_method(definition, site.name.view()) != nullptr) {
                        error = "ip=" + std::to_string(ip) + ": member '" + host_string(site.name) +
                                "' is a method and must be called";
                        return;
                    }
                    error = "ip=" + std::to_string(ip) + ": " + type_name(receiver.type) + " has no member '" +
                            host_string(site.name) + "'";
                    return;
                }

                const char* member_error = nullptr;
                Value result = field->function(*this, receiver, member_error);
                if (member_error != nullptr) {
                    error = "ip=" + std::to_string(ip) + ": " + member_error;
                    return;
                }
                stack._set_local(destination, result);
                ++ip;
                break;
            }

            case Op::SetMember: {
                const int receiver_index = GET_A(ins);
                const int source_index = GET_B(ins);
                const int site_index = GET_C(ins);
                if (static_cast<std::size_t>(site_index) >= member_pool.size()) {
                    error = "ip=" + std::to_string(ip) + ": invalid member assignment site";
                    return;
                }

                const Value& receiver = stack._local(receiver_index);
                const MemberSite& site = member_pool[site_index];
                if (receiver.is_instance()) {
                    receiver.as_instance()->set_field(site.name, stack._local(source_index));
                    ++ip;
                    break;
                }
                if (receiver.is_class()) {
                    receiver.as_class()->set_field(site.name, stack._local(source_index));
                    ++ip;
                    break;
                }
                error = "ip=" + std::to_string(ip) + ": cannot assign member '" + host_string(site.name) + "' on " +
                        type_name(receiver.type);
                return;
            }

            case Op::CallMember:
            case Op::CallMemberVararg: {
                const int base = GET_A(ins);
                const int receiver_index = GET_B(ins);
                const int site_index = GET_C(ins);
                if (static_cast<std::size_t>(site_index) >= member_pool.size()) {
                    error = "ip=" + std::to_string(ip) + ": invalid member call site";
                    return;
                }

                const MemberSite& site = member_pool[site_index];
                if (site.argument_count > MASK_C) {
                    error = "ip=" + std::to_string(ip) + ": invalid member argument count";
                    return;
                }

                std::size_t explicit_count = site.argument_count;
                if (GET_OP(ins) == Op::CallMemberVararg) {
                    if (varargs.size() > MASK_C - explicit_count) {
                        error = "ip=" + std::to_string(ip) + ": too many expanded member arguments";
                        return;
                    }
                    stack.reserve(stack.fp + base + 1 + static_cast<int>(explicit_count + varargs.size()));
                    for (std::size_t i = 0; i < varargs.size(); ++i) {
                        stack._set_local(base + 1 + static_cast<int>(explicit_count + i), varargs[i]);
                    }
                    explicit_count += varargs.size();
                }

                // base 保存 receiver/返回值，显式参数位于 base+1 ... base+n。
                // ensure 可能扩容，必须先于取 receiver 引用。
                (void)stack._local(base + static_cast<int>(explicit_count));
                const Value& receiver = stack._local(receiver_index);
                if (receiver.is_instance()) {
                    ObjectInstance* instance = receiver.as_instance();
                    // 先沿 Class 继承链确定这个名字是否是 method。只有确实
                    // 覆盖 method 的对象函数字段才自动接收 receiver 参数。
                    ClosureObject* method = instance->find_method(site.name);
                    const Value* field = instance->find_field(site.name);
                    if (field != nullptr) {
                        Value callee = *field;
                        if (!callee.is_function()) {
                            error = "ip=" + std::to_string(ip) + ": member '" + host_string(site.name) +
                                    "' is not callable";
                            return;
                        }
                        bool called = false;
                        if (method != nullptr) {
                            // 同名 Class method 槽决定调用约定：Object 字段中的
                            // 闭包覆盖方法后，仍以 local[0] = receiver 的方式调用。
                            ClosureObject* override_closure = callee.as_closure();
                            called = begin_closure_call(thread, base, base, override_closure,
                                static_cast<int>(explicit_count + 1), "method");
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
                        error = "ip=" + std::to_string(ip) + ": object " +
                                host_string(instance->class_value->class_name) + " has no member '" +
                                host_string(site.name) + "'";
                        return;
                    }
                    const bool called =
                        begin_closure_call(thread, base, base, method, static_cast<int>(explicit_count + 1), "method");
                    if (!called)
                        return;
                    refresh_active_function();
                    break;
                }
                if (receiver.is_class()) {
                    ClassObject* class_value = receiver.as_class();
                    Value callee = Value::null();
                    if (!class_value->find_class_member(site.name, callee)) {
                        error = "ip=" + std::to_string(ip) + ": class " + host_string(class_value->class_name) +
                                " has no member '" + host_string(site.name) + "'";
                        return;
                    }

                    if (!callee.is_function()) {
                        error =
                            "ip=" + std::to_string(ip) + ": member '" + host_string(site.name) + "' is not callable";
                        return;
                    }
                    const bool called =
                        begin_value_call(thread, base + 1, base, callee, static_cast<int>(explicit_count));
                    if (!called)
                        return;
                    refresh_active_function();
                    break;
                }
                const MemberDefinition& definition = resolve_members(receiver.type);

                // 字段优先于同名方法。字段值若为 Function，按普通函数调用，
                // 参数从 base+1 开始，返回值仍写入 base，不把 receiver 传入。
                const FieldDefinition* field = find_field(definition, site.name.view());
                if (field != nullptr) {
                    const char* member_error = nullptr;
                    Value callee = field->function(*this, receiver, member_error);
                    if (member_error != nullptr) {
                        error = "ip=" + std::to_string(ip) + ": " + member_error;
                        return;
                    }
                    if (!callee.is_function()) {
                        error =
                            "ip=" + std::to_string(ip) + ": member '" + host_string(site.name) + "' is not callable";
                        return;
                    }

                    const bool called =
                        begin_value_call(thread, base + 1, base, callee, static_cast<int>(explicit_count));
                    if (!called) {
                        return;
                    }
                    refresh_active_function();
                    break;
                }

                const MethodDefinition* method = find_method(definition, site.name.view());
                if (method == nullptr) {
                    error = "ip=" + std::to_string(ip) + ": " + type_name(receiver.type) + " has no member '" +
                            host_string(site.name) + "'";
                    return;
                }

                const Value* arguments = explicit_count == 0 ? nullptr : &stack._local(base + 1);
                const char* member_error = nullptr;
                Value result = method->function(*this, receiver, arguments, explicit_count, member_error);
                if (member_error != nullptr) {
                    error = "ip=" + std::to_string(ip) + ": " + member_error;
                    return;
                }
                stack._set_local(base, result);
                stack.truncate(stack.fp + base + 1);
                ++ip;
                break;
            }

            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge: {
                const int a = GET_A(ins);
                const int b = GET_B(ins);
                const int c = GET_C(ins);
                const Value left = stack._local(b);
                const Value right = stack._local(c);
                Value result = Value::null();
                if (!compare(GET_OP(ins), left, right, result)) {
                    return;
                }
                stack._set_local(a, result);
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
                    assert(static_cast<std::size_t>(ip + 1) < active_function.code.size());
                    const Instruction jump = active_function.code[static_cast<std::size_t>(ip + 1)];
                    assert(GET_OP(jump) == Op::Jump);
                    ip = GET_Ax(jump);
                } else {
                    ip += 2;
                }
                break;
            }

            case Op::MakeClosure: {
                const int destination = GET_A(ins);
                const int prototype_index = GET_Bx(ins);
                if (prototype_index < 0 || static_cast<std::size_t>(prototype_index) >= functions.size()) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "ip=%d: invalid function prototype", ip);
                    error = buf;
                    return;
                }

                ClosureObject* closure = instantiate_closure(active_unit, prototype_index, "closure");
                if (closure == nullptr)
                    return;

                Value value = Value::from_function(closure);
                stack._set_local(destination, value);
                ++ip;
                break;
            }

            case Op::MakeClass: {
                const int destination = GET_A(ins);
                const int prototype_index = GET_Bx(ins);
                if (prototype_index < 0 || static_cast<std::size_t>(prototype_index) >= classes.size()) {
                    error = "ip=" + std::to_string(ip) + ": invalid class prototype";
                    return;
                }

                const ClassPrototype& prototype = classes[prototype_index];
                ClassObject* class_object = allocate<ClassObject>(prototype.name);
                auto root = gc.root(class_object);
                for (const ClassMethodPrototype& method : prototype.methods) {
                    if (method.function_prototype >= functions.size()) {
                        error = "ip=" + std::to_string(ip) + ": invalid method prototype";
                        return;
                    }
                    ClosureObject* closure =
                        instantiate_closure(active_unit, method.function_prototype, "method closure");
                    if (closure == nullptr) {
                        return;
                    }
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

            case Op::GetUpvalue: {
                const int destination = GET_A(ins);
                const int index = GET_B(ins);
                if (current_closure == nullptr || static_cast<std::size_t>(index) >= current_closure->upvalue_count) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "ip=%d: invalid upvalue read", ip);
                    error = buf;
                    return;
                }
                stack._set_local(destination, read_upvalue(*current_closure->upvalues[index]));
                ++ip;
                break;
            }

            case Op::SetUpvalue: {
                const int index = GET_A(ins);
                const int source = GET_B(ins);
                if (current_closure == nullptr || static_cast<std::size_t>(index) >= current_closure->upvalue_count) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "ip=%d: invalid upvalue write", ip);
                    error = buf;
                    return;
                }
                write_upvalue(*current_closure->upvalues[index], stack._local(source));
                ++ip;
                break;
            }

            case Op::CloseUpvalues:
                close_upvalues(thread, static_cast<std::size_t>(stack.fp + GET_A(ins)));
                ++ip;
                break;

            case Op::GetGlobal: {
                const int destination = GET_A(ins);
                const int index = GET_Bx(ins);
                if (index < 0 || static_cast<std::size_t>(index) >= global_pool.size()) {
                    error = "ip=" + std::to_string(ip) + ": invalid global reference";
                    return;
                }
                const StringValue& name = global_pool[index];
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
                const Value value = static_cast<std::size_t>(index) < varargs.size()
                                        ? varargs[static_cast<std::size_t>(index)]
                                        : Value::null();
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
                call_stack.push_back({ip + 1, stack.fp, frame_base, current_closure, argument_count, std::move(varargs),
                    current_unit, current_function});
                stack.fp = frame_base;
                current_closure = nullptr;
                argument_count = static_cast<std::size_t>(nargs);
                varargs.clear();
                ip = target;
                break;
            }

            case Op::CallValue: {
                const int base = GET_A(ins);
                const int function_register = GET_B(ins);
                const int nargs = GET_C(ins);
                const Value& callee = stack._local(function_register);
                if (!begin_value_call(thread, base, base, callee, nargs))
                    return;
                if (current_unit != active_unit || current_function != active_function_index) {
                    active_unit = current_unit;
                    active_function_index = current_function;
                    active_prototype = &active_unit->function_prototypes[active_function_index];
                }
                break;
            }

            case Op::CallValueVararg: {
                const int base = GET_A(ins);
                const int function_register = GET_B(ins);
                const int fixed_count = GET_C(ins);
                if (varargs.size() > MASK_C - static_cast<std::size_t>(fixed_count)) {
                    error = "ip=" + std::to_string(ip) + ": too many expanded function arguments";
                    return;
                }
                const Value callee = stack._local(function_register);
                stack.reserve(stack.fp + base + fixed_count + static_cast<int>(varargs.size()));
                for (std::size_t i = 0; i < varargs.size(); ++i) {
                    stack._set_local(base + fixed_count + static_cast<int>(i), varargs[i]);
                }
                const int nargs = fixed_count + static_cast<int>(varargs.size());
                if (!begin_value_call(thread, base, base, callee, nargs))
                    return;
                refresh_active_function();
                break;
            }

            case Op::PrepareIterator: {
                const int iterator_register = GET_A(ins);
                const int callable_register = GET_B(ins);
                Value iterator = stack._local(iterator_register);
                Value callable = Value::null();
                bool used_factory = false;

                if (iterator.is_instance()) {
                    const Value* iter_field = find_object_field(iterator, ITER_METAMETHOD_NAME);
                    if (iter_field != nullptr) {
                        const Value factory = *iter_field;
                        const Value iterable = iterator;
                        if (!invoke_metamethod(factory, ITER_METAMETHOD_NAME, "iterator factory", &iterable, 1,
                                iterator)) {
                            return;
                        }
                        stack._set_local(iterator_register, iterator);
                        used_factory = true;
                    }
                }

                if (iterator.is_function()) {
                    callable = iterator;
                } else if (iterator.is_instance()) {
                    const Value* call_field = find_object_field(iterator, CALL_METAMETHOD_NAME);
                    if (call_field == nullptr) {
                        error = "ip=" + std::to_string(ip) + ": iterator object has no '__call' field";
                        return;
                    }
                    if (!call_field->is_function()) {
                        error = "ip=" + std::to_string(ip) + ": iterator '__call' field must be function";
                        return;
                    }
                    callable = *call_field;
                } else {
                    error = "ip=" + std::to_string(ip) +
                            (used_factory ? ": iterator '__iter' must return function or callable object"
                                          : ": iterator must be function or callable object");
                    return;
                }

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
                    called = begin_closure_call(thread, base, base, callable.as_closure(), 0, "iterator");
                } else {
                    stack._set_local(base, iterator);
                    called = begin_closure_call(thread, base, base, callable.as_closure(), 1, CALL_METAMETHOD_NAME);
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
                if (actual < 0) {
                    error = "ip=" + std::to_string(ip) + ": invalid call result base";
                    return;
                }
                if (actual == 0) {
                    assert(static_cast<std::size_t>(ip + 1) < active_function.code.size());
                    const Instruction jump = active_function.code[static_cast<std::size_t>(ip + 1)];
                    assert(GET_OP(jump) == Op::Jump);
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
                if (actual < 0) {
                    error = "ip=" + std::to_string(ip) + ": invalid call result base";
                    return;
                }
                if (actual > expected) {
                    stack.truncate(result_start + expected);
                } else if (actual < expected) {
                    stack.reserve(result_start + expected);
                    for (int i = actual; i < expected; ++i) {
                        stack.push(Value::null());
                    }
                }
                ++ip;
                break;
            }

            case Op::Ret: {
                int nret = GET_A(ins);
                if (call_stack.empty()) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "ip=%d: return outside function call", ip);
                    error = buf;
                    return;
                }
                finish_code_return(thread, 0, nret);
                refresh_active_function();
                break;
            }

            case Op::ReturnValue: {
                const int source = GET_A(ins);
                const int count = GET_B(ins);
                if (call_stack.empty()) {
                    char buf[128];
                    std::snprintf(buf, sizeof(buf), "ip=%d: return outside function call", ip);
                    error = buf;
                    return;
                }

                // 返回值已在当前栈帧中；按重叠方向直接搬到调用者的返回槽。
                finish_code_return(thread, source, count);
                if (current_unit != nullptr &&
                    (current_unit != active_unit || current_function != active_function_index)) {
                    active_unit = current_unit;
                    active_function_index = current_function;
                    active_prototype = &active_unit->function_prototypes[active_function_index];
                }
                break;
            }

            case Op::ReturnVararg: {
                const int source = GET_A(ins);
                const int fixed_count = GET_B(ins);
                if (call_stack.empty()) {
                    error = "ip=" + std::to_string(ip) + ": return outside function call";
                    return;
                }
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
                const bool crosses_c_function =
                    std::any_of(call_stack.begin(), call_stack.end(), [](const FrameInfo& frame) {
                        return frame.old_closure != nullptr && frame.old_closure->is_c_function();
                    });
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
