#pragma once

#include "value.h"
#include "stack.h"
#include <vector>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace alang {

#define ALANG_STRINGIFY_DETAIL(value) #value
#define ALANG_STRINGIFY(value) ALANG_STRINGIFY_DETAIL(value)

inline constexpr char VERSION_GLOBAL_NAME[] = "__version__";
inline constexpr char PRINT_GLOBAL_NAME[] = "print";

inline int builtin_print(VM& vm);

inline std::string version_string() {
    std::string result =
        "alang 0.1.0 (" __DATE__ ", " __TIME__ ") [";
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

#undef ALANG_STRINGIFY
#undef ALANG_STRINGIFY_DETAIL

// ============================================================================
// 指令：32 位定长，参考 Lua 的编码格式
//
//  iABC 格式（6+8+9+9 = 32）：
//   [ opcode : 6 ][ A : 8 ][ B : 9 ][ C : 9 ]
//    bit 0-5      6-13     14-22    23-31
//
//  iABx 格式（6+8+18 = 32）：
//   [ opcode : 6 ][ A : 8 ][ Bx : 18 ]
//    bit 0-5      6-13     14-31
// ============================================================================
using Instruction = uint32_t;

enum class Op : uint8_t {
    Move,       // iABC  A,B    : local[A] = local[B]
    LoadConst,  // iABx  A,Bx   : local[A] = constants[Bx]
    Add,        // iABC  A,B,C  : local[A] = local[B] + local[C]
    Sub,        // iABC  A,B,C  : local[A] = local[B] - local[C]
    Mul,        // iABC  A,B,C  : local[A] = local[B] * local[C]
    Div,        // iABC  A,B,C  : local[A] = local[B] / local[C]
    IDiv,       // iABC  A,B,C  : local[A] = local[B] // local[C]
    Mod,        // iABC  A,B,C  : local[A] = local[B] % local[C]
    BitAnd,     // iABC  A,B,C  : local[A] = local[B] & local[C]
    BitOr,      // iABC  A,B,C  : local[A] = local[B] | local[C]
    BitXor,     // iABC  A,B,C  : local[A] = local[B] ~ local[C]
    Shl,        // iABC  A,B,C  : local[A] = local[B] << local[C]
    Shr,        // iABC  A,B,C  : local[A] = local[B] >> local[C]
    Concat,     // iABC  A,B,C  : local[A] = local[B] .. local[C]
    Pos,        // iABC  A,B    : local[A] = +local[B]
    Neg,        // iABC  A,B    : local[A] = -local[B]
    BitNot,     // iABC  A,B    : local[A] = ~local[B]
    Not,        // iABC  A,B    : local[A] = !local[B]
    ToBool,     // iABC  A,B    : local[A] = bool(local[B])
    GetMember,  // iABC  A,B,C  : local[A] = local[B].member_sites[C]
    SetMember,  // iABC  A,B,C  : local[A].member_sites[C] = local[B]
    CallMember, // iABC  A,B,C  : 调用字段函数或方法；local[A] 是 receiver/返回槽
    Eq,         // iABC  A,B,C  : local[A] = local[B] == local[C]
    Ne,         // iABC  A,B,C  : local[A] = local[B] != local[C]
    Lt,         // iABC  A,B,C  : local[A] = local[B] <  local[C]
    Le,         // iABC  A,B,C  : local[A] = local[B] <= local[C]
    Gt,         // iABC  A,B,C  : local[A] = local[B] >  local[C]
    Ge,         // iABC  A,B,C  : local[A] = local[B] >= local[C]
    Jump,       // iABx  Bx     : jump to Bx
    JumpIfFalse,// iABx  A,Bx   : local[A] 为假则跳到 Bx
    JumpIfTrue, // iABx  A,Bx   : local[A] 为真则跳到 Bx
    MakeClosure,// iABx  A,Bx   : local[A] = closure(function_prototypes[Bx])
    MakeClass,  // iABx  A,Bx   : local[A] = class(class_prototypes[Bx])
    NewObject,  // iABC  A,B    : local[A] = new local[B]
    GetUpvalue, // iABC  A,B    : local[A] = current_closure.upvalues[B]
    SetUpvalue, // iABC  A,B    : current_closure.upvalues[A] = local[B]
    GetGlobal,  // iABx  A,Bx   : local[A] = globals[global_names[Bx]]
    Call,       // iABx  A,Bx   : 调用指令下标 Bx 处的代码块，A=参数个数
    CallValue,  // iABC  A,B,C  : 调用 local[B]，参数在 local[A..A+C)，结果返回 local[A]
    AdjustResults,// iABC A,B   : 将 local[A] 开始的上次调用结果调整为 B 个
    Ret,        // iABC  A      : 从当前调用返回，A=返回值个数（取自 local[0..A-1]）
    ReturnValue,// iABC  A,B    : 返回 local[A..A+B)，关闭 upvalue 后写回调用位置
    Halt,       // iABC         : 停止执行
};

// ---- 位域参数 ----
constexpr int SIZE_OP   = 6;
constexpr int SIZE_A    = 8;
constexpr int SIZE_B    = 9;
constexpr int SIZE_C    = 9;
constexpr int SIZE_Bx   = SIZE_B + SIZE_C; // 18

constexpr int POS_OP    = 0;
constexpr int POS_A     = POS_OP + SIZE_OP;   // 6
constexpr int POS_B     = POS_A  + SIZE_A;    // 14
constexpr int POS_C     = POS_B  + SIZE_B;    // 23
constexpr int POS_Bx    = POS_B;              // 14

constexpr uint32_t MASK_OP = (1u << SIZE_OP) - 1;
constexpr uint32_t MASK_A  = (1u << SIZE_A)  - 1;
constexpr uint32_t MASK_B  = (1u << SIZE_B)  - 1;
constexpr uint32_t MASK_C  = (1u << SIZE_C)  - 1;
constexpr uint32_t MASK_Bx = (1u << SIZE_Bx) - 1;

// ---- 编码 ----
inline Instruction makeABC(Op op, int a, int b, int c) {
    return  (uint32_t)op
         | ((uint32_t)(a & MASK_A)  << POS_A)
         | ((uint32_t)(b & MASK_B)  << POS_B)
         | ((uint32_t)(c & MASK_C)  << POS_C);
}

inline Instruction makeABx(Op op, int a, int bx) {
    return  (uint32_t)op
         | ((uint32_t)(a  & MASK_A)  << POS_A)
         | ((uint32_t)(bx & MASK_Bx) << POS_Bx);
}

// ---- 解码 ----
inline Op  GET_OP(Instruction i) { return (Op)(i & MASK_OP); }
inline int GET_A(Instruction i)  { return (i >> POS_A) & MASK_A; }
inline int GET_B(Instruction i)  { return (i >> POS_B) & MASK_B; }
inline int GET_C(Instruction i)  { return (i >> POS_C) & MASK_C; }
inline int GET_Bx(Instruction i) { return (i >> POS_Bx) & MASK_Bx; }

// ---- 指令工厂（便于手写字节码） ----
inline Instruction iMove(int dst, int src)         { return makeABC(Op::Move, dst, src, 0); }
inline Instruction iLoadConst(int dst, int kidx)   { return makeABx(Op::LoadConst, dst, kidx); }
inline Instruction iAdd(int dst, int lhs, int rhs) { return makeABC(Op::Add, dst, lhs, rhs); }
inline Instruction iSub(int dst, int lhs, int rhs) { return makeABC(Op::Sub, dst, lhs, rhs); }
inline Instruction iMul(int dst, int lhs, int rhs) { return makeABC(Op::Mul, dst, lhs, rhs); }
inline Instruction iDiv(int dst, int lhs, int rhs) { return makeABC(Op::Div, dst, lhs, rhs); }
inline Instruction iIDiv(int dst, int lhs, int rhs){ return makeABC(Op::IDiv, dst, lhs, rhs); }
inline Instruction iMod(int dst, int lhs, int rhs) { return makeABC(Op::Mod, dst, lhs, rhs); }
inline Instruction iBitAnd(int dst, int lhs, int rhs) { return makeABC(Op::BitAnd, dst, lhs, rhs); }
inline Instruction iBitOr(int dst, int lhs, int rhs) { return makeABC(Op::BitOr, dst, lhs, rhs); }
inline Instruction iBitXor(int dst, int lhs, int rhs) { return makeABC(Op::BitXor, dst, lhs, rhs); }
inline Instruction iShl(int dst, int lhs, int rhs) { return makeABC(Op::Shl, dst, lhs, rhs); }
inline Instruction iShr(int dst, int lhs, int rhs) { return makeABC(Op::Shr, dst, lhs, rhs); }
inline Instruction iConcat(int dst, int lhs, int rhs) { return makeABC(Op::Concat, dst, lhs, rhs); }
inline Instruction iPos(int dst, int src)         { return makeABC(Op::Pos, dst, src, 0); }
inline Instruction iNeg(int dst, int src)         { return makeABC(Op::Neg, dst, src, 0); }
inline Instruction iBitNot(int dst, int src)      { return makeABC(Op::BitNot, dst, src, 0); }
inline Instruction iNot(int dst, int src)         { return makeABC(Op::Not, dst, src, 0); }
inline Instruction iToBool(int dst, int src)      { return makeABC(Op::ToBool, dst, src, 0); }
inline Instruction iGetMember(int dst, int receiver, int site) {
    return makeABC(Op::GetMember, dst, receiver, site);
}
inline Instruction iSetMember(int receiver, int src, int site) {
    return makeABC(Op::SetMember, receiver, src, site);
}
inline Instruction iCallMember(int base, int receiver, int site) {
    return makeABC(Op::CallMember, base, receiver, site);
}
inline Instruction iEq(int dst, int lhs, int rhs)  { return makeABC(Op::Eq, dst, lhs, rhs); }
inline Instruction iNe(int dst, int lhs, int rhs)  { return makeABC(Op::Ne, dst, lhs, rhs); }
inline Instruction iLt(int dst, int lhs, int rhs)  { return makeABC(Op::Lt, dst, lhs, rhs); }
inline Instruction iLe(int dst, int lhs, int rhs)  { return makeABC(Op::Le, dst, lhs, rhs); }
inline Instruction iGt(int dst, int lhs, int rhs)  { return makeABC(Op::Gt, dst, lhs, rhs); }
inline Instruction iGe(int dst, int lhs, int rhs)  { return makeABC(Op::Ge, dst, lhs, rhs); }
inline Instruction iJump(int target) { return makeABx(Op::Jump, 0, target); }
inline Instruction iJumpIfFalse(int src, int target) { return makeABx(Op::JumpIfFalse, src, target); }
inline Instruction iJumpIfTrue(int src, int target) { return makeABx(Op::JumpIfTrue, src, target); }
inline Instruction iMakeClosure(int dst, int prototype) { return makeABx(Op::MakeClosure, dst, prototype); }
inline Instruction iMakeClass(int dst, int prototype) { return makeABx(Op::MakeClass, dst, prototype); }
inline Instruction iNewObject(int dst, int class_value) {
    return makeABC(Op::NewObject, dst, class_value, 0);
}
inline Instruction iGetUpvalue(int dst, int upvalue) { return makeABC(Op::GetUpvalue, dst, upvalue, 0); }
inline Instruction iSetUpvalue(int upvalue, int src) { return makeABC(Op::SetUpvalue, upvalue, src, 0); }
inline Instruction iGetGlobal(int dst, int global) { return makeABx(Op::GetGlobal, dst, global); }
inline Instruction iCall(int nargs, int target) { return makeABx(Op::Call, nargs, target); }
inline Instruction iCallValue(int base, int function, int nargs) {
    return makeABC(Op::CallValue, base, function, nargs);
}
inline Instruction iAdjustResults(int base, int count) {
    return makeABC(Op::AdjustResults, base, count, 0);
}
inline Instruction iRet(int nret)            { return makeABC(Op::Ret, nret, 0, 0); }
inline Instruction iReturnValues(int src, int count) {
    return makeABC(Op::ReturnValue, src, count, 0);
}
inline Instruction iReturnValue(int src)      { return iReturnValues(src, 1); }
inline Instruction iHalt()                         { return makeABC(Op::Halt, 0, 0, 0); }

// ============================================================================
// 调试：打印一个 Value
// ============================================================================
inline std::string value_text(const Value& v) {
    char buffer[128];
    switch (v.type) {
        case ValueType::Null: return "type=null null";
        case ValueType::Bool:
            return std::string("type=bool ") + (v.as_bool() ? "true" : "false");
        case ValueType::Int:
            std::snprintf(
                buffer, sizeof(buffer),
                "type=int %lld", (long long)v.as_int());
            return buffer;
        case ValueType::Float:
            std::snprintf(buffer, sizeof(buffer), "type=float %f", v.as_float());
            return buffer;
        case ValueType::Function:
            std::snprintf(
                buffer, sizeof(buffer),
                "type=function function@%llu",
                (unsigned long long)v.as_function());
            return buffer;
        case ValueType::CFunction:
            std::snprintf(
                buffer, sizeof(buffer),
                "type=cfunction cfunction@0x%llx",
                static_cast<unsigned long long>(
                    reinterpret_cast<std::uintptr_t>(v.as_c_function())));
            return buffer;
        case ValueType::ShortString:
        case ValueType::String:
            return "type=string \"" + std::string(v.as_string_view()) + "\"";
        case ValueType::Bytes:
            std::snprintf(
                buffer, sizeof(buffer),
                "type=bytes [%zu bytes]", v.as_bytes()->data.size());
            return buffer;
        case ValueType::Class:
            return "type=class class " + v.as_class()->class_name;
        case ValueType::Object:
            return "type=object object of " +
                v.as_instance()->class_value->class_name;
    }
    return "type=unknown ?";
}

inline std::string print_text(const Value& value) {
    char buffer[128];
    switch (value.type) {
        case ValueType::Null:
            return "null";
        case ValueType::Bool:
            return value.as_bool() ? "true" : "false";
        case ValueType::Int:
            std::snprintf(
                buffer, sizeof(buffer),
                "%lld", static_cast<long long>(value.as_int()));
            return buffer;
        case ValueType::Float:
            std::snprintf(buffer, sizeof(buffer), "%.15g", value.as_float());
            return buffer;
        case ValueType::Function:
            std::snprintf(
                buffer, sizeof(buffer),
                "function@%llu",
                static_cast<unsigned long long>(value.as_function()));
            return buffer;
        case ValueType::CFunction:
            std::snprintf(
                buffer, sizeof(buffer),
                "cfunction@0x%llx",
                static_cast<unsigned long long>(
                    reinterpret_cast<std::uintptr_t>(value.as_c_function())));
            return buffer;
        case ValueType::ShortString:
        case ValueType::String:
            return std::string(value.as_string_view());
        case ValueType::Bytes:
            std::snprintf(
                buffer, sizeof(buffer),
                "[%zu bytes]", value.as_bytes()->data.size());
            return buffer;
        case ValueType::Class:
            return "class " + value.as_class()->class_name;
        case ValueType::Object:
            return "object of " + value.as_instance()->class_value->class_name;
    }
    return "?";
}

inline Value bool_eval(const Value& value, const char*& out_error) {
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

// ============================================================================
// 运算辅助函数
// ============================================================================
inline Value arith_eval(Op op, const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    const bool lf = lhs.is_float();
    const bool rf = rhs.is_float();
    if (!(lhs.is_int() || lf) || !(rhs.is_int() || rf)) {
        out_error = "arithmetic operand must be int or float";
        return Value::null();
    }
    const bool to_float = lf || rf;
    const double dl = lf ? lhs.as_float() : (double)lhs.as_int();
    const double dr = rf ? rhs.as_float() : (double)rhs.as_int();
    switch (op) {
        case Op::Add: return to_float ? Value(dl + dr) : Value(lhs.as_int() + rhs.as_int());
        case Op::Sub: return to_float ? Value(dl - dr) : Value(lhs.as_int() - rhs.as_int());
        case Op::Mul: return to_float ? Value(dl * dr) : Value(lhs.as_int() * rhs.as_int());
        case Op::Div:
            if (dr == 0.0) {
                out_error = "division by zero";
                return Value::null();
            }
            return to_float ? Value(dl / dr) : Value(lhs.as_int() / rhs.as_int());
        case Op::IDiv:
        case Op::Mod: {
            if (dr == 0.0) {
                out_error = "division by zero";
                return Value::null();
            }
            if (to_float) {
                const double quotient = std::floor(dl / dr);
                return op == Op::IDiv ? Value(quotient) : Value(dl - quotient * dr);
            }
            const std::int64_t left = lhs.as_int();
            const std::int64_t right = rhs.as_int();
            if (left == std::numeric_limits<std::int64_t>::min() && right == -1) {
                out_error = "integer division overflow";
                return Value::null();
            }
            std::int64_t quotient = left / right;
            const std::int64_t remainder = left % right;
            if (remainder != 0 && ((remainder < 0) != (right < 0))) {
                --quotient;
            }
            return op == Op::IDiv
                ? Value(quotient)
                : Value(left - quotient * right);
        }
        default:
            out_error = "unknown arithmetic operator";
            return Value::null();
    }
}

inline Value bit_eval(Op op, const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    if (!lhs.is_int() || !rhs.is_int()) {
        out_error = "bitwise operand must be int";
        return Value::null();
    }
    const std::int64_t left = lhs.as_int();
    const std::int64_t right = rhs.as_int();
    switch (op) {
        case Op::BitAnd: return Value(left & right);
        case Op::BitOr: return Value(left | right);
        case Op::BitXor: return Value(left ^ right);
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

inline Value unary_eval(Op op, const Value& operand, const char*& out_error) {
    out_error = nullptr;
    switch (op) {
        case Op::Pos:
            if (operand.is_int()) return Value(operand.as_int());
            if (operand.is_float()) return Value(operand.as_float());
            out_error = "unary + operand must be int or float";
            break;
        case Op::Neg:
            if (operand.is_int()) {
                if (operand.as_int() == std::numeric_limits<std::int64_t>::min()) {
                    out_error = "integer negation overflow";
                    break;
                }
                return Value(-operand.as_int());
            }
            if (operand.is_float()) return Value(-operand.as_float());
            out_error = "unary - operand must be int or float";
            break;
        case Op::BitNot:
            if (operand.is_int()) return Value(~operand.as_int());
            out_error = "unary ~ operand must be int";
            break;
        case Op::Not:
        {
            Value boolean = bool_eval(operand, out_error);
            return out_error == nullptr
                ? Value(!boolean.as_bool())
                : Value::null();
        }
        default:
            out_error = "unknown unary operator";
            break;
    }
    return Value::null();
}

inline Value cmp_eval(char op, const Value& lhs, const Value& rhs, const char*& out_error) {
    out_error = nullptr;
    const bool numeric = (lhs.is_int() || lhs.is_float()) &&
                         (rhs.is_int() || rhs.is_float());
    if (op == '=' || op == '!') {
        bool equal = false;
        if (numeric) {
            const double left = lhs.is_float() ? lhs.as_float() : (double)lhs.as_int();
            const double right = rhs.is_float() ? rhs.as_float() : (double)rhs.as_int();
            equal = left == right;
        } else if (lhs.is_string() && rhs.is_string()) {
            equal = lhs.as_string_view() == rhs.as_string_view();
        } else if (lhs.type == rhs.type) {
            switch (lhs.type) {
                case ValueType::Null: equal = true; break;
                case ValueType::Bool: equal = lhs.as_bool() == rhs.as_bool(); break;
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
                case ValueType::Float: break;
                case ValueType::ShortString:
                case ValueType::String: break; // 已由上面的统一字符串分支处理
            }
        }
        return Value(op == '=' ? equal : !equal);
    }

    bool result = false;
    if (numeric) {
        const double dl = lhs.is_float() ? lhs.as_float() : (double)lhs.as_int();
        const double dr = rhs.is_float() ? rhs.as_float() : (double)rhs.as_int();
        switch (op) {
            case '<': result = dl < dr; break;
            case 'm': result = dl <= dr; break;
            case '>': result = dl > dr; break;
            case 'g': result = dl >= dr; break;
            default: out_error = "unknown comparison operator"; return Value::null();
        }
    } else if (lhs.is_string() && rhs.is_string()) {
        const std::string_view left = lhs.as_string_view();
        const std::string_view right = rhs.as_string_view();
        switch (op) {
            case '<': result = left < right; break;
            case 'm': result = left <= right; break;
            case '>': result = left > right; break;
            case 'g': result = left >= right; break;
            default: out_error = "unknown comparison operator"; return Value::null();
        }
    } else {
        out_error = "comparison operands must both be numeric or string";
        return Value::null();
    }
    return Value(result);
}

// ============================================================================
// 调用帧元信息
// 帧元信息（返回地址、旧帧指针）单独存放在 call_stack 中，不占值栈槽位。
// 这样值栈上参数与局部变量连续，返回值可直接覆盖参数位置，天然栈平衡。
// ============================================================================
struct FrameInfo {
    int ret_ip;      // 返回地址（调用指令的下一条）
    int old_fp;      // 调用者的帧指针
    int return_slot; // 返回值在整个值栈中的绝对下标
    ClosureObject* old_closure; // 暂存调用者对当前闭包的 owning 引用
};

struct UpvalueDescriptor {
    bool from_local; // true: 父函数 local；false: 父函数 upvalue
    std::uint16_t index;
};

struct FunctionPrototype {
    std::uint64_t entry{0};
    std::size_t arity{0};
    std::vector<UpvalueDescriptor> upvalues;
};

struct ClassMethodPrototype {
    std::string name;
    std::size_t function_prototype;
};

struct ClassPrototype {
    std::string name;
    std::vector<ClassMethodPrototype> methods;
};

struct MemberSite {
    std::string name;
    std::size_t argument_count;
};

// ============================================================================
// 虚拟机
//   ip         : 指令指针
//   stack      : 运行时栈（含帧指针 fp，存局部变量/参数/返回值）
//   call_stack : 调用帧栈（存返回地址与旧 fp）
//   code       : 字节码序列（每条 32 位）
//   constants  : 常量池
//   member_sites : 成员名与方法实参数量
//   error      : 运行时错误信息
// ============================================================================
struct VM {
    using MemberResolver = const MemberDefinition& (*)(ValueType);

    std::vector<Instruction> code;
    std::vector<Value> constants;
    std::vector<FunctionPrototype> function_prototypes;
    std::vector<ClassPrototype> class_prototypes;
    std::vector<MemberSite> member_sites;
    ValueFields globals;
    std::vector<std::string> global_names;
    std::vector<FrameInfo> call_stack;
    std::unordered_map<std::size_t, UpvalueObject*> open_upvalues;
    std::string error;
    int ip = 0;
    Stack stack;
    ClosureObject* current_closure = nullptr; // VM 持有当前调用闭包的一个引用
    MemberResolver resolve_members = member_definition;

    VM() {
        Value version = Value::from_string(version_string());
        Value print = Value::from_c_function(builtin_print, 1);
        try {
            define_global(VERSION_GLOBAL_NAME, version);
            define_global(PRINT_GLOBAL_NAME, print);
        } catch (...) {
            version.release();
            print.release();
            release_value_fields(globals);
            throw;
        }
        version.release();
        print.release();
    }
    VM(const VM&) = delete;
    VM& operator=(const VM&) = delete;

    ~VM() {
        if (current_closure != nullptr) {
            current_closure->release();
        }
        for (const FrameInfo& frame : call_stack) {
            if (frame.old_closure != nullptr) {
                frame.old_closure->release();
            }
        }
        for (auto& item : open_upvalues) {
            item.second->release(); // open_upvalues 持有一个引用
        }
        for (Value& value : constants) {
            value.release();
        }
        release_value_fields(globals);
    }

    const Value* find_global(const std::string& name) const {
        return find_value_field(globals, name);
    }

    void define_global(const std::string& name, const Value& value) {
        set_value_field(globals, name, value);
    }

    UpvalueObject* capture_upvalue(std::size_t stack_index) {
        const auto found = open_upvalues.find(stack_index);
        if (found != open_upvalues.end()) {
            return found->second;
        }
        UpvalueObject* upvalue = new UpvalueObject(stack_index);
        open_upvalues.emplace(stack_index, upvalue);
        return upvalue;
    }

    const Value& read_upvalue(const UpvalueObject& upvalue) {
        return upvalue.is_open()
            ? stack.at(static_cast<int>(upvalue.stack_index))
            : upvalue.closed;
    }

    void write_upvalue(UpvalueObject& upvalue, const Value& value) {
        if (upvalue.is_open()) {
            stack.set_at(static_cast<int>(upvalue.stack_index), value);
        } else {
            upvalue.set_closed(value);
        }
    }

    void close_upvalues(std::size_t first_stack_index) {
        for (auto it = open_upvalues.begin(); it != open_upvalues.end();) {
            UpvalueObject* upvalue = it->second;
            if (it->first < first_stack_index) {
                ++it;
                continue;
            }
            upvalue->close(stack.at(static_cast<int>(it->first)));
            it = open_upvalues.erase(it);
            upvalue->release(); // 释放 open_upvalues 的 owning 引用
        }
    }

    ClosureObject* instantiate_closure(
        const FunctionPrototype& prototype,
        const char* kind) {
        if (prototype.entry >= code.size()) {
            error = "ip=" + std::to_string(ip) + ": invalid " + kind + " entry";
            return nullptr;
        }

        ClosureObject* closure = new ClosureObject(
            prototype.entry, prototype.arity);
        for (const UpvalueDescriptor& descriptor : prototype.upvalues) {
            UpvalueObject* upvalue = nullptr;
            if (descriptor.from_local) {
                upvalue = capture_upvalue(
                    static_cast<std::size_t>(stack.fp) + descriptor.index);
            } else if (current_closure != nullptr &&
                       descriptor.index < current_closure->upvalues.size()) {
                upvalue = current_closure->upvalues[descriptor.index];
            } else {
                closure->release();
                error = "ip=" + std::to_string(ip) + ": invalid " + kind +
                    " upvalue descriptor";
                return nullptr;
            }
            closure->add_upvalue(upvalue);
        }
        return closure;
    }

    bool begin_code_call(
        int base,
        int return_slot,
        std::uint64_t target,
        std::size_t arity,
        int nargs,
        ClosureObject* closure,
        const char* kind,
        std::size_t hidden_arguments = 0) {
        if (target >= code.size()) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "ip=%d: invalid %s entry", ip, kind);
            error = buf;
            return false;
        }
        if (arity != static_cast<std::size_t>(nargs)) {
            char buf[160];
            const std::size_t visible_arity =
                arity >= hidden_arguments ? arity - hidden_arguments : arity;
            const std::size_t visible_arguments =
                static_cast<std::size_t>(nargs) >= hidden_arguments
                    ? static_cast<std::size_t>(nargs) - hidden_arguments
                    : static_cast<std::size_t>(nargs);
            std::snprintf(
                buf, sizeof(buf),
                "ip=%d: %s expects %zu arguments, got %zu",
                ip,
                kind,
                visible_arity,
                visible_arguments);
            error = buf;
            return false;
        }

        // current_closure 的 ownership 移入 FrameInfo；新调用的闭包由 VM
        // 单独 retain。普通函数和 Class 方法共用 ClosureObject。
        const int caller_fp = stack.fp;
        call_stack.push_back({
            ip + 1, caller_fp, caller_fp + return_slot, current_closure});
        if (closure != nullptr) closure->retain();
        stack.fp = caller_fp + base;
        current_closure = closure;
        ip = static_cast<int>(target);
        return true;
    }

    bool begin_c_function_call(
        int base,
        int return_slot,
        ClosureObject* closure,
        int nargs,
        const char* kind,
        std::size_t hidden_arguments = 0) {
        assert(closure != nullptr && closure->is_c_function());
        if (closure->arity != static_cast<std::size_t>(nargs)) {
            char buf[160];
            const std::size_t visible_arity = closure->arity >= hidden_arguments
                ? closure->arity - hidden_arguments
                : closure->arity;
            const std::size_t visible_arguments =
                static_cast<std::size_t>(nargs) >= hidden_arguments
                    ? static_cast<std::size_t>(nargs) - hidden_arguments
                    : static_cast<std::size_t>(nargs);
            std::snprintf(
                buf, sizeof(buf),
                "ip=%d: %s expects %zu arguments, got %zu",
                ip,
                kind,
                visible_arity,
                visible_arguments);
            error = buf;
            return false;
        }

        const int caller_fp = stack.fp;
        const int caller_ip = ip;
        const int original_stack_size = stack.size();
        ClosureObject* caller_closure = current_closure;
        closure->retain();
        stack.fp = caller_fp + base;
        current_closure = closure;

        int result_count = 0;
        try {
            result_count = closure->c_function(*this);
        } catch (...) {
            stack.truncate(original_stack_size);
            stack.fp = caller_fp;
            current_closure = caller_closure;
            closure->release();
            throw;
        }

        if (!error.empty()) {
            stack.truncate(original_stack_size);
            stack.fp = caller_fp;
            current_closure = caller_closure;
            closure->release();
            return false;
        }
        if (result_count < 0 || result_count > stack.size() - stack.fp) {
            error = "ip=" + std::to_string(caller_ip) +
                ": C function returned an invalid result count";
            stack.truncate(original_stack_size);
            stack.fp = caller_fp;
            current_closure = caller_closure;
            closure->release();
            return false;
        }

        std::vector<Value> results;
        results.reserve(static_cast<std::size_t>(result_count));
        for (int i = 0; i < result_count; ++i) {
            results.push_back(stack.local(i).retain_copy());
        }

        stack.fp = caller_fp;
        current_closure = caller_closure;
        closure->release();
        const int absolute_return_slot = caller_fp + return_slot;
        for (int i = 0; i < result_count; ++i) {
            stack.set_at(
                absolute_return_slot + i,
                results[static_cast<std::size_t>(i)]);
            results[static_cast<std::size_t>(i)].release();
        }
        stack.truncate(absolute_return_slot + result_count);
        ip = caller_ip + 1;
        return true;
    }

    bool begin_closure_call(
        int base,
        int return_slot,
        ClosureObject* closure,
        int nargs,
        const char* kind,
        std::size_t hidden_arguments = 0) {
        assert(closure != nullptr);
        if (closure->is_c_function()) {
            return begin_c_function_call(
                base,
                return_slot,
                closure,
                nargs,
                kind,
                hidden_arguments);
        }
        return begin_code_call(
            base,
            return_slot,
            closure->entry,
            closure->arity,
            nargs,
            closure,
            kind,
            hidden_arguments);
    }

    bool begin_value_call(
        int base,
        int return_slot,
        const Value& callee,
        int nargs,
        const char* kind = "function",
        std::size_t hidden_arguments = 0) {
        if (!callee.is_function()) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "ip=%d: call target must be function", ip);
            error = buf;
            return false;
        }

        ClosureObject* closure = callee.as_closure();
        return begin_closure_call(
            base,
            return_slot,
            closure,
            nargs,
            kind,
            hidden_arguments);
    }

    int push_closure(std::uint64_t entry, std::size_t arity = 0) {
        if (entry >= code.size()) {
            throw std::out_of_range("closure entry is outside VM code");
        }
        Value closure = Value::from_function(entry, arity);
        const int slot = stack.size();
        try {
            stack.push(closure);
        } catch (...) {
            closure.release();
            throw;
        }
        closure.release();
        return slot;
    }

    // 调用宿主栈上的函数值。参数紧跟函数，但调用区间不必位于栈顶；
    // 调用完成后，函数和参数会被实际返回值替换，后面的值保持不变。
    // 因此多个 compile 结果可以同时留在栈上，并按任意顺序调用。
    bool call(int function_slot, int argument_count = 0) {
        if (!call_stack.empty() || current_closure != nullptr || stack.fp != 0) {
            error = "VM is already executing a call";
            return false;
        }
        if (!error.empty()) return false;
        if (function_slot < 0 || function_slot >= stack.size() ||
            argument_count < 0 ||
            argument_count > stack.size() - function_slot - 1) {
            error = "invalid host call stack range";
            return false;
        }
        if (!stack.at(function_slot).is_function()) {
            error = "host call target must be function";
            return false;
        }
        if (code.size() >= static_cast<std::size_t>(
                std::numeric_limits<int>::max())) {
            error = "VM code is too large to call from host";
            return false;
        }

        const int consumed_end = function_slot + argument_count + 1;
        const int call_base = stack.size();

        // 被调帧必须位于当前宿主值之后。先复制参数，既不要求调用区间在
        // 栈顶，也不会让被调函数的局部变量覆盖其后的其他 chunk/value。
        try {
            Stack arguments;
            for (int i = 0; i < argument_count; ++i) {
                arguments.push(stack.at(function_slot + 1 + i));
            }
            for (const Value& argument : arguments.slots) {
                stack.push(argument);
            }
        } catch (...) {
            stack.truncate(call_base);
            throw;
        }

        // begin_value_call 会把 ip + 1 保存为宿主返回地址。把当前 ip 放在
        // code 尾后，chunk 返回后 run 自然结束，而不会落入另一个 chunk。
        ip = static_cast<int>(code.size());
        const Value& callee = stack.at(function_slot);
        if (!begin_value_call(
                call_base,
                call_base,
                callee,
                argument_count)) {
            stack.truncate(call_base);
            return false;
        }
        run();
        if (error.empty() &&
            (!call_stack.empty() || current_closure != nullptr || stack.fp != 0)) {
            error = "host-called function ended without returning";
        }
        if (!error.empty()) return false;

        // ReturnValue 把结果写在临时调用区。先保留结果和调用区间后面的值，
        // 再用结果替换原来的函数与参数。
        Stack replacement;
        for (int i = call_base; i < stack.size(); ++i) {
            replacement.push(stack.at(i));
        }
        for (int i = consumed_end; i < call_base; ++i) {
            replacement.push(stack.at(i));
        }
        stack.truncate(function_slot);
        for (const Value& value : replacement.slots) {
            stack.push(value);
        }
        return true;
    }

    void run() {
        while (ip < (int)code.size()) {
            Instruction ins = code[ip];
            switch (GET_OP(ins)) {
                case Op::Move: {
                    int a = GET_A(ins);
                    int b = GET_B(ins);
                    stack.set_local(a, stack.local(b));
                    ++ip;
                    break;
                }

                case Op::LoadConst: {
                    int a  = GET_A(ins);
                    int bx = GET_Bx(ins);
                    stack.set_local(a, constants[bx]);
                    ++ip;
                    break;
                }

                case Op::Add:
                case Op::Sub:
                case Op::Mul:
                case Op::Div:
                case Op::IDiv:
                case Op::Mod: {
                    int a = GET_A(ins);
                    int b = GET_B(ins);
                    int c = GET_C(ins);
                    const char* err = nullptr;
                    Value result = arith_eval(
                        GET_OP(ins), stack.local(b), stack.local(c), err);
                    if (err) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "ip=%d: %s", ip, err);
                        error = buf;
                        return;
                    }
                    stack.set_local(a, result);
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
                    const char* err = nullptr;
                    Value result = bit_eval(
                        GET_OP(ins), stack.local(b), stack.local(c), err);
                    if (err) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "ip=%d: %s", ip, err);
                        error = buf;
                        return;
                    }
                    stack.set_local(a, result);
                    ++ip;
                    break;
                }

                case Op::Concat: {
                    const int a = GET_A(ins);
                    const Value& left = stack.local(GET_B(ins));
                    const Value& right = stack.local(GET_C(ins));
                    if (!left.is_string() || !right.is_string()) {
                        char buf[128];
                        std::snprintf(
                            buf, sizeof(buf),
                            "ip=%d: concatenation operand must be string", ip);
                        error = buf;
                        return;
                    }
                    std::string joined;
                    joined.reserve(
                        left.as_string_view().size() + right.as_string_view().size());
                    joined.append(left.as_string_view());
                    joined.append(right.as_string_view());
                    Value result = Value::from_string(joined);
                    stack.set_local(a, result);
                    result.release();
                    ++ip;
                    break;
                }

                case Op::Pos:
                case Op::Neg:
                case Op::BitNot:
                case Op::Not: {
                    const int a = GET_A(ins);
                    const int b = GET_B(ins);
                    const char* err = nullptr;
                    Value result = unary_eval(GET_OP(ins), stack.local(b), err);
                    if (err) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "ip=%d: %s", ip, err);
                        error = buf;
                        return;
                    }
                    stack.set_local(a, result);
                    ++ip;
                    break;
                }

                case Op::ToBool: {
                    const int a = GET_A(ins);
                    const int b = GET_B(ins);
                    const char* err = nullptr;
                    Value result = bool_eval(stack.local(b), err);
                    if (err) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "ip=%d: %s", ip, err);
                        error = buf;
                        return;
                    }
                    stack.set_local(a, result);
                    ++ip;
                    break;
                }

                case Op::GetMember: {
                    const int destination = GET_A(ins);
                    const int receiver_index = GET_B(ins);
                    const int site_index = GET_C(ins);
                    if (static_cast<std::size_t>(site_index) >= member_sites.size()) {
                        error = "ip=" + std::to_string(ip) +
                            ": invalid member access site";
                        return;
                    }

                    const Value& receiver = stack.local(receiver_index);
                    const MemberSite& site = member_sites[site_index];
                    if (receiver.is_instance()) {
                        const ObjectInstance* instance = receiver.as_instance();
                        const Value* field = instance->find_field(site.name);
                        if (field != nullptr) {
                            stack.set_local(destination, *field);
                            ++ip;
                            break;
                        }
                        if (instance->find_method(site.name) != nullptr) {
                            error = "ip=" + std::to_string(ip) + ": member '" +
                                site.name + "' is a method and must be called";
                            return;
                        }
                        error = "ip=" + std::to_string(ip) + ": object " +
                            instance->class_value->class_name +
                            " has no member '" + site.name + "'";
                        return;
                    }
                    if (receiver.is_class()) {
                        const ClassObject* class_value = receiver.as_class();
                        const Value* field = class_value->find_field(site.name);
                        if (field != nullptr) {
                            stack.set_local(destination, *field);
                            ++ip;
                            break;
                        }
                        error = "ip=" + std::to_string(ip) + ": class " +
                            class_value->class_name + " has no member '" +
                            site.name + "'";
                        return;
                    }
                    const MemberDefinition& definition = resolve_members(receiver.type);
                    const FieldDefinition* field = find_field(definition, site.name);
                    if (field == nullptr) {
                        if (find_method(definition, site.name) != nullptr) {
                            error = "ip=" + std::to_string(ip) + ": member '" +
                                site.name + "' is a method and must be called";
                            return;
                        }
                        error = "ip=" + std::to_string(ip) + ": " +
                            type_name(receiver.type) + " has no member '" +
                            site.name + "'";
                        return;
                    }

                    const char* member_error = nullptr;
                    Value result = field->function(receiver, member_error);
                    if (member_error != nullptr) {
                        error = "ip=" + std::to_string(ip) + ": " + member_error;
                        result.release();
                        return;
                    }
                    stack.set_local(destination, result);
                    result.release();
                    ++ip;
                    break;
                }

                case Op::SetMember: {
                    const int receiver_index = GET_A(ins);
                    const int source_index = GET_B(ins);
                    const int site_index = GET_C(ins);
                    if (static_cast<std::size_t>(site_index) >= member_sites.size()) {
                        error = "ip=" + std::to_string(ip) +
                            ": invalid member assignment site";
                        return;
                    }

                    const Value& receiver = stack.local(receiver_index);
                    const MemberSite& site = member_sites[site_index];
                    if (receiver.is_instance()) {
                        receiver.as_instance()->set_field(
                            site.name, stack.local(source_index));
                        ++ip;
                        break;
                    }
                    if (receiver.is_class()) {
                        receiver.as_class()->set_field(
                            site.name, stack.local(source_index));
                        ++ip;
                        break;
                    }
                    error = "ip=" + std::to_string(ip) + ": cannot assign member '" +
                        site.name + "' on " + type_name(receiver.type);
                    return;
                }

                case Op::CallMember: {
                    const int base = GET_A(ins);
                    const int receiver_index = GET_B(ins);
                    const int site_index = GET_C(ins);
                    if (static_cast<std::size_t>(site_index) >= member_sites.size()) {
                        error = "ip=" + std::to_string(ip) +
                            ": invalid member call site";
                        return;
                    }

                    const MemberSite& site = member_sites[site_index];
                    if (site.argument_count > MASK_C) {
                        error = "ip=" + std::to_string(ip) +
                            ": invalid member argument count";
                        return;
                    }

                    // base 保存 receiver/返回值，显式参数位于 base+1 ... base+n。
                    // ensure 可能扩容，必须先于取 receiver 引用。
                    stack.local(base + static_cast<int>(site.argument_count));
                    const Value& receiver = stack.local(receiver_index);
                    if (receiver.is_instance()) {
                        ObjectInstance* instance = receiver.as_instance();
                        const Value* field = instance->find_field(site.name);
                        ClosureObject* method = instance->find_method(site.name);
                        if (field != nullptr) {
                            Value callee = field->retain_copy();
                            if (!callee.is_function()) {
                                error = "ip=" + std::to_string(ip) + ": member '" +
                                    site.name + "' is not callable";
                                callee.release();
                                return;
                            }
                            bool called = false;
                            if (method != nullptr) {
                                // 同名 Class method 槽决定调用约定：Object 字段中的
                                // 闭包覆盖方法后，仍以 local[0] = this 的方式调用。
                                ClosureObject* override_closure = callee.as_closure();
                                called = begin_closure_call(
                                    base,
                                    base,
                                    override_closure,
                                    static_cast<int>(site.argument_count + 1),
                                    "method",
                                    1);
                            } else {
                                // 不对应方法槽的函数字段仍是普通 callback，不注入 this。
                                called = begin_value_call(
                                    base + 1,
                                    base,
                                    callee,
                                    static_cast<int>(site.argument_count));
                            }
                            callee.release();
                            if (!called) return;
                            break;
                        }

                        if (method == nullptr) {
                            error = "ip=" + std::to_string(ip) + ": object " +
                                instance->class_value->class_name +
                                " has no member '" + site.name + "'";
                            return;
                        }
                        const bool called = begin_closure_call(
                            base,
                            base,
                            method,
                            static_cast<int>(site.argument_count + 1),
                            "method",
                            1);
                        if (!called) return;
                        break;
                    }
                    if (receiver.is_class()) {
                        ClassObject* class_value = receiver.as_class();
                        const Value* field = class_value->find_field(site.name);
                        if (field == nullptr) {
                            error = "ip=" + std::to_string(ip) + ": class " +
                                class_value->class_name + " has no member '" +
                                site.name + "'";
                            return;
                        }

                        Value callee = field->retain_copy();
                        if (!callee.is_function()) {
                            error = "ip=" + std::to_string(ip) + ": member '" +
                                site.name + "' is not callable";
                            callee.release();
                            return;
                        }
                        const bool called = begin_value_call(
                            base + 1,
                            base,
                            callee,
                            static_cast<int>(site.argument_count));
                        callee.release();
                        if (!called) return;
                        break;
                    }
                    const MemberDefinition& definition = resolve_members(receiver.type);

                    // 字段优先于同名方法。字段值若为 Function，按普通函数调用，
                    // 参数从 base+1 开始，返回值仍写入 base，不把 receiver 传入。
                    const FieldDefinition* field = find_field(definition, site.name);
                    if (field != nullptr) {
                        const char* member_error = nullptr;
                        Value callee = field->function(receiver, member_error);
                        if (member_error != nullptr) {
                            error = "ip=" + std::to_string(ip) + ": " + member_error;
                            callee.release();
                            return;
                        }
                        if (!callee.is_function()) {
                            error = "ip=" + std::to_string(ip) + ": member '" +
                                site.name + "' is not callable";
                            callee.release();
                            return;
                        }

                        const bool called = begin_value_call(
                            base + 1,
                            base,
                            callee,
                            static_cast<int>(site.argument_count));
                        callee.release();
                        if (!called) {
                            return;
                        }
                        break;
                    }

                    const MethodDefinition* method = find_method(definition, site.name);
                    if (method == nullptr) {
                        error = "ip=" + std::to_string(ip) + ": " +
                            type_name(receiver.type) + " has no member '" +
                            site.name + "'";
                        return;
                    }

                    const Value* arguments = site.argument_count == 0
                        ? nullptr
                        : &stack.local(base + 1);
                    const char* member_error = nullptr;
                    Value result = method->function(
                        receiver,
                        arguments,
                        site.argument_count,
                        member_error);
                    if (member_error != nullptr) {
                        error = "ip=" + std::to_string(ip) + ": " + member_error;
                        result.release();
                        return;
                    }
                    stack.set_local(base, result);
                    result.release();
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
                    int a = GET_A(ins);
                    int b = GET_B(ins);
                    int c = GET_C(ins);
                    char op = (GET_OP(ins) == Op::Eq) ? '='
                            : (GET_OP(ins) == Op::Ne) ? '!'
                            : (GET_OP(ins) == Op::Lt) ? '<'
                            : (GET_OP(ins) == Op::Le) ? 'm'
                            : (GET_OP(ins) == Op::Gt) ? '>' : 'g';
                    const char* err = nullptr;
                    Value result = cmp_eval(op, stack.local(b), stack.local(c), err);
                    if (err) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "ip=%d: %s", ip, err);
                        error = buf;
                        return;
                    }
                    stack.set_local(a, result);
                    ++ip;
                    break;
                }

                case Op::Jump:
                    ip = GET_Bx(ins);
                    break;

                case Op::JumpIfFalse:
                case Op::JumpIfTrue: {
                    const Value& condition = stack.local(GET_A(ins));
                    if (!condition.is_bool()) {
                        char buf[128];
                        std::snprintf(
                            buf, sizeof(buf),
                            "ip=%d: conditional jump operand must be bool", ip);
                        error = buf;
                        return;
                    }
                    const bool jump = GET_OP(ins) == Op::JumpIfTrue
                        ? condition.as_bool()
                        : !condition.as_bool();
                    ip = jump ? GET_Bx(ins) : ip + 1;
                    break;
                }

                case Op::MakeClosure: {
                    const int destination = GET_A(ins);
                    const int prototype_index = GET_Bx(ins);
                    if (prototype_index < 0 ||
                        static_cast<std::size_t>(prototype_index) >=
                            function_prototypes.size()) {
                        char buf[128];
                        std::snprintf(
                            buf, sizeof(buf),
                            "ip=%d: invalid function prototype", ip);
                        error = buf;
                        return;
                    }

                    ClosureObject* closure = instantiate_closure(
                        function_prototypes[prototype_index], "closure");
                    if (closure == nullptr) return;

                    Value value = Value::from_function(closure);
                    stack.set_local(destination, value);
                    value.release();
                    ++ip;
                    break;
                }

                case Op::MakeClass: {
                    const int destination = GET_A(ins);
                    const int prototype_index = GET_Bx(ins);
                    if (prototype_index < 0 ||
                        static_cast<std::size_t>(prototype_index) >=
                            class_prototypes.size()) {
                        error = "ip=" + std::to_string(ip) +
                            ": invalid class prototype";
                        return;
                    }

                    const ClassPrototype& prototype =
                        class_prototypes[prototype_index];
                    ClassObject* class_object = new ClassObject(prototype.name);
                    for (const ClassMethodPrototype& method : prototype.methods) {
                        if (method.function_prototype >= function_prototypes.size()) {
                            class_object->release();
                            error = "ip=" + std::to_string(ip) +
                                ": invalid method prototype";
                            return;
                        }
                        ClosureObject* closure = instantiate_closure(
                            function_prototypes[method.function_prototype],
                            "method closure");
                        if (closure == nullptr) {
                            class_object->release();
                            return;
                        }
                        class_object->add_method(method.name, closure);
                        closure->release();
                    }

                    Value value = Value::from_class(class_object);
                    stack.set_local(destination, value);
                    value.release();
                    ++ip;
                    break;
                }

                case Op::NewObject: {
                    const int destination = GET_A(ins);
                    const Value& class_value = stack.local(GET_B(ins));
                    if (!class_value.is_class()) {
                        error = "ip=" + std::to_string(ip) +
                            ": new expects class value, got " +
                            type_name(class_value.type);
                        return;
                    }
                    if (!class_value.as_class()->newable) {
                        error = "ip=" + std::to_string(ip) + ": class " +
                            class_value.as_class()->class_name +
                            " cannot be used with new";
                        return;
                    }
                    Value value = Value::from_instance(
                        new ObjectInstance(class_value.as_class()));
                    stack.set_local(destination, value);
                    value.release();
                    ++ip;
                    break;
                }

                case Op::GetUpvalue: {
                    const int destination = GET_A(ins);
                    const int index = GET_B(ins);
                    if (current_closure == nullptr ||
                        static_cast<std::size_t>(index) >=
                            current_closure->upvalues.size()) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "ip=%d: invalid upvalue read", ip);
                        error = buf;
                        return;
                    }
                    stack.set_local(
                        destination,
                        read_upvalue(*current_closure->upvalues[index]));
                    ++ip;
                    break;
                }

                case Op::SetUpvalue: {
                    const int index = GET_A(ins);
                    const int source = GET_B(ins);
                    if (current_closure == nullptr ||
                        static_cast<std::size_t>(index) >=
                            current_closure->upvalues.size()) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "ip=%d: invalid upvalue write", ip);
                        error = buf;
                        return;
                    }
                    write_upvalue(
                        *current_closure->upvalues[index],
                        stack.local(source));
                    ++ip;
                    break;
                }

                case Op::GetGlobal: {
                    const int destination = GET_A(ins);
                    const int index = GET_Bx(ins);
                    if (index < 0 ||
                        static_cast<std::size_t>(index) >= global_names.size()) {
                        error = "ip=" + std::to_string(ip) +
                            ": invalid global reference";
                        return;
                    }
                    const std::string& name = global_names[index];
                    const Value* value = find_global(name);
                    if (value == nullptr) {
                        error = "ip=" + std::to_string(ip) +
                            ": undefined global '" + name + "'";
                        return;
                    }
                    stack.set_local(destination, *value);
                    ++ip;
                    break;
                }

                case Op::Call: {
                    int nargs  = GET_A(ins);
                    int target = GET_Bx(ins);
                    // 参数已由调用者压在栈顶：stack[sp-nargs .. sp-1]
                    // 保存帧元信息到 call_stack，参数成为被调函数的 local[0..nargs-1]
                    const int frame_base = stack.size() - nargs;
                    call_stack.push_back({
                        ip + 1, stack.fp, frame_base, current_closure});
                    stack.fp = frame_base;
                    current_closure = nullptr;
                    ip = target;
                    break;
                }

                case Op::CallValue: {
                    const int base = GET_A(ins);
                    const int function = GET_B(ins);
                    const int nargs = GET_C(ins);
                    const Value& callee = stack.local(function);
                    if (!begin_value_call(base, base, callee, nargs)) return;
                    break;
                }

                case Op::AdjustResults: {
                    const int base = GET_A(ins);
                    const int expected = GET_B(ins);
                    const int result_start = stack.fp + base;
                    const int actual = stack.size() - result_start;
                    if (actual < 0) {
                        error = "ip=" + std::to_string(ip) +
                            ": invalid call result base";
                        return;
                    }
                    if (actual > expected) {
                        stack.truncate(result_start + expected);
                    } else if (actual < expected) {
                        stack.ensure(result_start + expected - 1);
                    }
                    ++ip;
                    break;
                }

                case Op::Ret: {
                    int nret = GET_A(ins);
                    if (call_stack.empty()) {
                        char buf[128];
                        std::snprintf(
                            buf, sizeof(buf),
                            "ip=%d: return outside function call", ip);
                        error = buf;
                        return;
                    }
                    FrameInfo fi = call_stack.back();
                    std::vector<Value> results;
                    results.reserve(static_cast<std::size_t>(nret));
                    for (int i = 0; i < nret; ++i) {
                        results.push_back(stack.local(i).retain_copy());
                    }

                    // 必须在覆盖返回槽和截断栈之前关闭当前帧的 open upvalue。
                    close_upvalues(static_cast<std::size_t>(stack.fp));
                    for (int i = 0; i < nret; ++i) {
                        stack.set_at(fi.return_slot + i, results[static_cast<std::size_t>(i)]);
                        results[static_cast<std::size_t>(i)].release();
                    }
                    stack.truncate(fi.return_slot + nret);
                    call_stack.pop_back();
                    if (current_closure != nullptr) current_closure->release();
                    stack.fp = fi.old_fp;
                    current_closure = fi.old_closure;
                    ip = fi.ret_ip;
                    break;
                }

                case Op::ReturnValue: {
                    const int source = GET_A(ins);
                    const int count = GET_B(ins);
                    if (call_stack.empty()) {
                        char buf[128];
                        std::snprintf(
                            buf, sizeof(buf),
                            "ip=%d: return outside function call", ip);
                        error = buf;
                        return;
                    }

                    // 先保留全部结果，再关闭 upvalue。返回槽可以与帧起点不同：
                    // 字段函数从 receiver 后建帧，但仍把结果写回 receiver 槽。
                    std::vector<Value> results;
                    results.reserve(static_cast<std::size_t>(count));
                    for (int i = 0; i < count; ++i) {
                        results.push_back(stack.local(source + i).retain_copy());
                    }
                    const int frame_base = stack.fp;
                    FrameInfo fi = call_stack.back();
                    close_upvalues(static_cast<std::size_t>(frame_base));
                    for (int i = 0; i < count; ++i) {
                        stack.set_at(
                            fi.return_slot + i,
                            results[static_cast<std::size_t>(i)]);
                        results[static_cast<std::size_t>(i)].release();
                    }
                    stack.truncate(fi.return_slot + count);

                    call_stack.pop_back();
                    if (current_closure != nullptr) current_closure->release();
                    stack.fp = fi.old_fp;
                    current_closure = fi.old_closure;
                    ip = fi.ret_ip;
                    break;
                }

                case Op::Halt:
                    return;
            }
        }
    }
};

// CFunction ABI：参数位于当前帧 local[0..arity)，返回值由函数写入
// local[0..result_count)，C++ 返回值是结果数量。
inline int builtin_print(VM& vm) {
    const Value& argument = vm.stack.local(0);
    const std::string text = print_text(argument);
    std::cout.write(text.data(), static_cast<std::streamsize>(text.size()));
    std::cout.put('\n');
    return 0;
}

inline const char* op_name(Op op) {
    switch (op) {
        case Op::Move:       return "Move";
        case Op::LoadConst:  return "LoadConst";
        case Op::Add:        return "Add";
        case Op::Sub:        return "Sub";
        case Op::Mul:        return "Mul";
        case Op::Div:        return "Div";
        case Op::IDiv:       return "IDiv";
        case Op::Mod:        return "Mod";
        case Op::BitAnd:     return "BitAnd";
        case Op::BitOr:      return "BitOr";
        case Op::BitXor:     return "BitXor";
        case Op::Shl:        return "Shl";
        case Op::Shr:        return "Shr";
        case Op::Concat:     return "Concat";
        case Op::Pos:        return "Pos";
        case Op::Neg:        return "Neg";
        case Op::BitNot:     return "BitNot";
        case Op::Not:        return "Not";
        case Op::ToBool:     return "ToBool";
        case Op::GetMember:  return "GetMember";
        case Op::SetMember:  return "SetMember";
        case Op::CallMember: return "CallMember";
        case Op::Eq:         return "Eq";
        case Op::Ne:         return "Ne";
        case Op::Lt:         return "Lt";
        case Op::Le:         return "Le";
        case Op::Gt:         return "Gt";
        case Op::Ge:         return "Ge";
        case Op::Jump:       return "Jump";
        case Op::JumpIfFalse:return "JumpIfFalse";
        case Op::JumpIfTrue: return "JumpIfTrue";
        case Op::MakeClosure:return "MakeClosure";
        case Op::MakeClass:  return "MakeClass";
        case Op::NewObject:  return "NewObject";
        case Op::GetUpvalue: return "GetUpvalue";
        case Op::SetUpvalue: return "SetUpvalue";
        case Op::GetGlobal:  return "GetGlobal";
        case Op::Call:       return "Call";
        case Op::CallValue:  return "CallValue";
        case Op::AdjustResults:return "AdjustResults";
        case Op::Ret:        return "Ret";
        case Op::ReturnValue:return "ReturnValue";
        case Op::Halt:       return "Halt";
    }
    return "?";
}

inline void dump_bytecode(const VM& vm, std::FILE* output = stdout) {
    std::fprintf(output, "=== globals (%zu) ===\n", vm.globals.size());
    for (const auto& global : vm.globals) {
        const std::string value = value_text(global.second);
        std::fprintf(
            output, "%s = %s\n", global.first.c_str(), value.c_str());
    }

    std::fprintf(output, "\n=== constants (%zu) ===\n", vm.constants.size());
    for (std::size_t i = 0; i < vm.constants.size(); ++i) {
        const std::string text = value_text(vm.constants[i]);
        std::fprintf(output, "K%-3zu %s\n", i, text.c_str());
    }

    std::fprintf(
        output, "\n=== function prototypes (%zu) ===\n",
        vm.function_prototypes.size());
    for (std::size_t i = 0; i < vm.function_prototypes.size(); ++i) {
        const FunctionPrototype& prototype = vm.function_prototypes[i];
        std::fprintf(
            output, "P%-3zu entry=%llu arity=%zu upvalues=%zu",
            i,
            static_cast<unsigned long long>(prototype.entry),
            prototype.arity,
            prototype.upvalues.size());
        for (const UpvalueDescriptor& upvalue : prototype.upvalues) {
            std::fprintf(
                output, " [%s:%u]",
                upvalue.from_local ? "local" : "upvalue",
                static_cast<unsigned>(upvalue.index));
        }
        std::fputc('\n', output);
    }

    std::fprintf(
        output, "\n=== class prototypes (%zu) ===\n",
        vm.class_prototypes.size());
    for (std::size_t i = 0; i < vm.class_prototypes.size(); ++i) {
        const ClassPrototype& prototype = vm.class_prototypes[i];
        std::fprintf(
            output, "C%-3zu name=%s methods=%zu\n",
            i,
            prototype.name.c_str(),
            prototype.methods.size());
        for (const ClassMethodPrototype& method : prototype.methods) {
            std::fprintf(
                output, "      method %s prototype=%zu\n",
                method.name.c_str(),
                method.function_prototype);
        }
    }

    std::fprintf(output, "\n=== member sites (%zu) ===\n", vm.member_sites.size());
    for (std::size_t i = 0; i < vm.member_sites.size(); ++i) {
        const MemberSite& site = vm.member_sites[i];
        std::fprintf(
            output,
            "M%-3zu name=%s arguments=%zu\n",
            i,
            site.name.c_str(),
            site.argument_count);
    }

    std::fprintf(
        output, "\n=== global references (%zu) ===\n",
        vm.global_names.size());
    for (std::size_t i = 0; i < vm.global_names.size(); ++i) {
        std::fprintf(output, "G%-3zu name=%s\n", i, vm.global_names[i].c_str());
    }

    std::fprintf(output, "\n=== bytecode (%zu instructions) ===\n", vm.code.size());
    for (std::size_t pc = 0; pc < vm.code.size(); ++pc) {
        const Instruction instruction = vm.code[pc];
        const Op op = GET_OP(instruction);
        const int a = GET_A(instruction);
        const int b = GET_B(instruction);
        const int c = GET_C(instruction);
        const int bx = GET_Bx(instruction);
        std::fprintf(
            output, "%04zu  %08X  %-13s ",
            pc, static_cast<unsigned>(instruction), op_name(op));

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
            case Op::Pos:
            case Op::Neg:
            case Op::BitNot:
            case Op::Not:
            case Op::ToBool:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::GetMember:
                std::fprintf(output, "r%d, r%d, M%d", a, b, c);
                break;
            case Op::SetMember:
                std::fprintf(output, "r%d, r%d, M%d", a, b, c);
                break;
            case Op::CallMember:
                std::fprintf(output, "base=r%d, receiver=r%d, M%d", a, b, c);
                break;
            case Op::Jump:
                std::fprintf(output, "%d", bx);
                break;
            case Op::JumpIfFalse:
            case Op::JumpIfTrue:
                std::fprintf(output, "r%d, %d", a, bx);
                break;
            case Op::MakeClosure:
                std::fprintf(output, "r%d, P%d", a, bx);
                break;
            case Op::MakeClass:
                std::fprintf(output, "r%d, C%d", a, bx);
                break;
            case Op::NewObject:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::GetUpvalue:
                std::fprintf(output, "r%d, U%d", a, b);
                break;
            case Op::SetUpvalue:
                std::fprintf(output, "U%d, r%d", a, b);
                break;
            case Op::GetGlobal:
                std::fprintf(output, "r%d, G%d", a, bx);
                break;
            case Op::Call:
                std::fprintf(output, "nargs=%d, entry=%d", a, bx);
                break;
            case Op::CallValue:
                std::fprintf(output, "base=r%d, function=r%d, nargs=%d", a, b, c);
                break;
            case Op::AdjustResults:
                std::fprintf(output, "base=r%d, count=%d", a, b);
                break;
            case Op::Ret:
                std::fprintf(output, "nret=%d", a);
                break;
            case Op::ReturnValue:
                std::fprintf(output, "base=r%d, count=%d", a, b);
                break;
            case Op::Halt:
                break;
        }
        std::fputc('\n', output);
    }
    std::fputc('\n', output);
}

} // namespace alang
