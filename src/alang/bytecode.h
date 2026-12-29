#pragma once

#include <cstdint>
#include <cstdio>

namespace alang {

// ============================================================================
// 指令：32 位定长，操作码编码在最高 7 位，解码时右移为连续枚举值。
//
//  iABC: [ opcode : 7 ][ K : 1 ][ A : 8 ][ B : 8 ][ C : 8 ]
//          bit 25-31     24      16-23     8-15      0-7
//
//  iABx: [ opcode : 7 ][ K : 1 ][ A : 8 ][ Bx : 16 ]
//          bit 25-31     24      16-23      0-15
//
//  iAx:  [ opcode : 7 ][ Ax : 25 ]
//          bit 25-31      0-24
//
// 对二元算数、比较、位运算和 TestCompare，K=1 表示 C 是 0..255 的整数立即数；其他指令 K=0。
// ============================================================================
using Instruction = uint32_t;

constexpr int SIZE_OP = 7;
constexpr int SIZE_K = 1;
constexpr int SIZE_A = 8;
constexpr int SIZE_B = 8;
constexpr int SIZE_C = 8;
constexpr int SIZE_Bx = SIZE_B + SIZE_C;
constexpr int SIZE_Ax = 32 - SIZE_OP;

constexpr int POS_C = 0;
constexpr int POS_B = POS_C + SIZE_C;
constexpr int POS_A = POS_B + SIZE_B;
constexpr int POS_K = POS_A + SIZE_A;
constexpr int POS_OP = POS_K + SIZE_K;

constexpr Instruction MASK_OP = ((1u << SIZE_OP) - 1u) << POS_OP;
constexpr Instruction MASK_K = ((1u << SIZE_K) - 1u) << POS_K;
constexpr Instruction MASK_A = (1u << SIZE_A) - 1u;
constexpr Instruction MASK_B = (1u << SIZE_B) - 1u;
constexpr Instruction MASK_C = (1u << SIZE_C) - 1u;
constexpr Instruction MASK_Bx = (1u << SIZE_Bx) - 1u;
constexpr Instruction MASK_Ax = (1u << SIZE_Ax) - 1u;

enum class Op : uint8_t {
    Move,             // iABC  A,B    : local[A] = local[B]
    LoadConst,        // iABx  A,Bx   : local[A] = constants[Bx]
    LoadInt,          // iABx  A,Bx   : local[A] = int64(Bx)
    Add,              // iABC  A,B,C  : local[A] = local[B] + local[C]
    Sub,              // iABC  A,B,C  : local[A] = local[B] - local[C]
    Mul,              // iABC  A,B,C  : local[A] = local[B] * local[C]
    Div,              // iABC  A,B,C  : local[A] = local[B] / local[C]
    IDiv,             // iABC  A,B,C  : local[A] = local[B] // local[C]
    Mod,              // iABC  A,B,C  : local[A] = local[B] % local[C]
    BitAnd,           // iABC  A,B,C  : local[A] = local[B] & local[C]
    BitOr,            // iABC  A,B,C  : local[A] = local[B] | local[C]
    BitXor,           // iABC  A,B,C  : local[A] = local[B] ~ local[C]
    Shl,              // iABC  A,B,C  : local[A] = local[B] << local[C]
    Shr,              // iABC  A,B,C  : local[A] = local[B] >> local[C]
    Positive,         // iABC  A,B    : local[A] = +local[B]
    Negative,         // iABC  A,B    : local[A] = -local[B]
    BitNot,           // iABC  A,B    : local[A] = ~local[B]
    Not,              // iABC  A,B    : local[A] = !local[B]
    GetMember,        // iABC  A,B,C  : local[A] = local[B][local[C]]
    GetMemberConst,   // iABx  A,Bx   : in place: local[A] = local[A][constants[Bx]]
    SetMember,        // iABC  A,B,C  : local[A][local[C]] = local[B]
    SetField,         // iABC  A,B,C  : directly set local[A].fields[local[C]] = local[B]
    CallMember,       // iABC  A,B,C  : call local[A][name] with C arguments; K selects constants[B] over local[B]
    CallMemberVararg, // iABC A,B,C : same name selection, with C fixed arguments followed by ...
    Eq,               // iABC  A,B,C  : local[A] = local[B] == local[C]
    Ne,               // iABC  A,B,C  : local[A] = local[B] != local[C]
    Lt,               // iABC  A,B,C  : local[A] = local[B] <  local[C]
    Le,               // iABC  A,B,C  : local[A] = local[B] <= local[C]
    Gt,               // iABC  A,B,C  : local[A] = local[B] >  local[C]
    Ge,               // iABC  A,B,C  : local[A] = local[B] >= local[C]
    Is,               // iABC  A,B,C  : local[A] = local[B] is local[C]
    Jump,             // iAx   Ax     : jump to current function's instruction Ax
    TestFalse,        // iABC  A      : false executes next Jump, true skips it
    TestTrue,         // iABC  A      : true executes next Jump, false skips it
    MakeClosure,      // iABx  A,Bx   : local[A] = closure(function_prototypes[Bx])
    MakeClass,        // iABx  A,Bx   : local[A] = class(class_prototypes[Bx])
    SetClassBase,     // iABC  A,B    : local[A].base = local[B]
    NewObject,        // iABC  A,B    : local[A] = new local[B]
    MakePlainObject,  // iABC  A      : local[A] = a new classless field object
    GetUpvalue,       // iABC  A,B    : local[A] = current_closure.upvalues[B]
    SetUpvalue,       // iABC  A,B    : current_closure.upvalues[A] = local[B]
    CloseUpvalues,    // iABC  A      : close open upvalues for local[A..]
    GetGlobal,        // iABC  A,B    : local[A] = globals[local[B]]
    GetGlobalConst,   // iABx  A,Bx   : local[A] = globals[constants[Bx]]
    GetVararg,        // iABC  A,B    : local[A] = varargs[B]，越界补 null
    Call,             // iABx  A,Bx   : call a block in the current function, A = argument count
    CallValue,        // iABC A,B,C : 调用 local[B]，保留实际返回值数量
    CallValueVararg,  // iABC A,B,C : 在 C 个固定参数后展开 ...，保留实际返回值数量
    PrepareIterator,  // iABC A,B   : cache iterator local[A]'s callable in B
    CallIterator,     // iABC A,B,C : call cached local[C] for iterator local[B], return at local[A]
    TestNoResults,    // iABC A     : zero results execute next Jump, otherwise skip it
    AdjustResults,    // iABC A,B   : 将 local[A] 开始的上次调用结果调整为 B 个
    Ret,              // iABC  A      : 从当前调用返回，A=返回值个数（取自 local[0..A-1]）
    ReturnValue,      // iABC  A,B    : 返回 local[A..A+B)，写回调用位置
    ReturnVararg,     // iABC  A,B    : 返回 B 个固定值，随后展开当前 ...
    YieldValue,       // iABC  A,B    : 暂停并产出 local[A..A+B)
    YieldVararg,      // iABC  A,B    : 暂停并产出 B 个固定值，随后展开当前 ...
    AddI,             // iABC  A,B,C  : local[A] = local[B] + int(C)
    ModI,             // iABC  A,B,C  : local[A] = local[B] % int(C)
    TestEqInt,        // iABx  A,Bx   : local[A] == int(Bx), then consume the following Jump
    TestLtIntK,       // iABx  A,Bx   : local[A] < integer constants[Bx], then consume the following Jump
    AddInt,           // iABC  A,B,C  : integer fast path for local[B] + local[C]
    SubInt,           // iABC  A,B,C  : integer fast path for local[B] - local[C]
    TestCompare,      // iABC  A,B,C  : A=comparison index (0..5) + 6 when jumping on true; B op C
    ReturnCall,       // iABC  A,B    : return B fixed values followed by the last call's actual results
    CallValueResults, // iABC  A      : call local[A] with arguments through stack top; results start at A
    CallMemberResults, // iABx  A,Bx   : call local[A+1][constants[Bx]] with arguments through stack top
    TestNotNull,      // iABC  A      : non-null executes next Jump, null skips it
    MakeArray,        // iABC  A      : local[A] = a new array
    ArrayAppend,      // iABC  A,B    : append local[B] to array local[A]
};

static_assert(POS_OP + SIZE_OP == 32, "instruction fields must fill 32 bits");
static_assert(static_cast<Instruction>(Op::ArrayAppend) < (1u << SIZE_OP), "opcode field is too small");
static_assert(static_cast<int>(Op::Ge) - static_cast<int>(Op::Eq) == 5,
    "TestCompare encoding requires contiguous comparison opcodes");

// ---- 编码 ----
inline Instruction makeABC(Op op, int a, int b, int c) {
    return static_cast<Instruction>(op) << POS_OP | (static_cast<Instruction>(a) & MASK_A) << POS_A |
           (static_cast<Instruction>(b) & MASK_B) << POS_B | (static_cast<Instruction>(c) & MASK_C);
}

inline Instruction makeABx(Op op, int a, int bx) {
    return static_cast<Instruction>(op) << POS_OP | (static_cast<Instruction>(a) & MASK_A) << POS_A |
           (static_cast<Instruction>(bx) & MASK_Bx);
}

inline Instruction makeAx(Op op, int ax) {
    return static_cast<Instruction>(op) << POS_OP | (static_cast<Instruction>(ax) & MASK_Ax);
}

// For arithmetic, bitwise, comparison and TestCompare, K changes C from a register to an unsigned int8 literal.
inline Instruction withImmediateC(Instruction instruction) { return instruction | MASK_K; }

// ---- 解码 ----
inline Op GET_OP(Instruction i) { return static_cast<Op>((i & MASK_OP) >> POS_OP); }
inline int GET_A(Instruction i) { return static_cast<uint8_t>(i >> POS_A); }
inline int GET_B(Instruction i) { return static_cast<uint8_t>(i >> POS_B); }
inline int GET_C(Instruction i) { return static_cast<uint8_t>(i); }
inline int GET_Bx(Instruction i) { return static_cast<int>(i & MASK_Bx); }
inline int GET_Ax(Instruction i) { return static_cast<int>(i & MASK_Ax); }
inline bool GET_K(Instruction i) { return (i & MASK_K) != 0; }

// ---- 指令工厂（便于手写字节码） ----
inline Instruction iMove(int dst, int src) { return makeABC(Op::Move, dst, src, 0); }
inline Instruction iLoadConst(int dst, int kidx) { return makeABx(Op::LoadConst, dst, kidx); }
inline Instruction iLoadInt(int dst, int value) { return makeABx(Op::LoadInt, dst, value); }
inline Instruction iAddI(int dst, int src, int immediate) { return makeABC(Op::AddI, dst, src, immediate); }
inline Instruction iModI(int dst, int src, int immediate) { return makeABC(Op::ModI, dst, src, immediate); }
inline Instruction iAddInt(int dst, int lhs, int rhs) { return makeABC(Op::AddInt, dst, lhs, rhs); }
inline Instruction iSubInt(int dst, int lhs, int rhs) { return makeABC(Op::SubInt, dst, lhs, rhs); }
inline Instruction iAdd(int dst, int lhs, int rhs) { return makeABC(Op::Add, dst, lhs, rhs); }
inline Instruction iSub(int dst, int lhs, int rhs) { return makeABC(Op::Sub, dst, lhs, rhs); }
inline Instruction iMul(int dst, int lhs, int rhs) { return makeABC(Op::Mul, dst, lhs, rhs); }
inline Instruction iDiv(int dst, int lhs, int rhs) { return makeABC(Op::Div, dst, lhs, rhs); }
inline Instruction iIDiv(int dst, int lhs, int rhs) { return makeABC(Op::IDiv, dst, lhs, rhs); }
inline Instruction iMod(int dst, int lhs, int rhs) { return makeABC(Op::Mod, dst, lhs, rhs); }
inline Instruction iBitAnd(int dst, int lhs, int rhs) { return makeABC(Op::BitAnd, dst, lhs, rhs); }
inline Instruction iBitOr(int dst, int lhs, int rhs) { return makeABC(Op::BitOr, dst, lhs, rhs); }
inline Instruction iBitXor(int dst, int lhs, int rhs) { return makeABC(Op::BitXor, dst, lhs, rhs); }
inline Instruction iShl(int dst, int lhs, int rhs) { return makeABC(Op::Shl, dst, lhs, rhs); }
inline Instruction iShr(int dst, int lhs, int rhs) { return makeABC(Op::Shr, dst, lhs, rhs); }
inline Instruction iPositive(int dst, int src) { return makeABC(Op::Positive, dst, src, 0); }
inline Instruction iNegative(int dst, int src) { return makeABC(Op::Negative, dst, src, 0); }
inline Instruction iBitNot(int dst, int src) { return makeABC(Op::BitNot, dst, src, 0); }
inline Instruction iNot(int dst, int src) { return makeABC(Op::Not, dst, src, 0); }
inline Instruction iGetMember(int dst, int receiver, int name) { return makeABC(Op::GetMember, dst, receiver, name); }
inline Instruction iGetMemberConst(int target, int name) { return makeABx(Op::GetMemberConst, target, name); }
inline Instruction iSetMember(int receiver, int src, int name) { return makeABC(Op::SetMember, receiver, src, name); }
inline Instruction iSetField(int receiver, int src, int key) { return makeABC(Op::SetField, receiver, src, key); }
inline Instruction iCallMember(int base, int name, int nargs) { return makeABC(Op::CallMember, base, name, nargs); }
inline Instruction iCallMemberConst(int base, int name, int nargs) {
    return iCallMember(base, name, nargs) | MASK_K;
}
inline Instruction iCallMemberVararg(int base, int name, int fixed_count) {
    return makeABC(Op::CallMemberVararg, base, name, fixed_count);
}
inline Instruction iCallMemberVarargConst(int base, int name, int fixed_count) {
    return iCallMemberVararg(base, name, fixed_count) | MASK_K;
}
inline Instruction iEq(int dst, int lhs, int rhs) { return makeABC(Op::Eq, dst, lhs, rhs); }
inline Instruction iNe(int dst, int lhs, int rhs) { return makeABC(Op::Ne, dst, lhs, rhs); }
inline Instruction iLt(int dst, int lhs, int rhs) { return makeABC(Op::Lt, dst, lhs, rhs); }
inline Instruction iLe(int dst, int lhs, int rhs) { return makeABC(Op::Le, dst, lhs, rhs); }
inline Instruction iGt(int dst, int lhs, int rhs) { return makeABC(Op::Gt, dst, lhs, rhs); }
inline Instruction iGe(int dst, int lhs, int rhs) { return makeABC(Op::Ge, dst, lhs, rhs); }
inline Instruction iIs(int dst, int value, int type) { return makeABC(Op::Is, dst, value, type); }
inline Instruction iJump(int target) { return makeAx(Op::Jump, target); }
inline Instruction iTestFalse(int src) { return makeABC(Op::TestFalse, src, 0, 0); }
inline Instruction iTestTrue(int src) { return makeABC(Op::TestTrue, src, 0, 0); }
inline Instruction iTestNotNull(int src) { return makeABC(Op::TestNotNull, src, 0, 0); }
inline Instruction iTestEqInt(int src, int immediate) { return makeABx(Op::TestEqInt, src, immediate); }
inline Instruction iTestLtIntK(int src, int constant) { return makeABx(Op::TestLtIntK, src, constant); }
inline Instruction iTestCompare(int comparison, int lhs, int rhs, bool jump_on_true = false) {
    return makeABC(Op::TestCompare, comparison + (jump_on_true ? 6 : 0), lhs, rhs);
}
inline Instruction iMakeClosure(int dst, int prototype) { return makeABx(Op::MakeClosure, dst, prototype); }
inline Instruction iMakeClass(int dst, int prototype) { return makeABx(Op::MakeClass, dst, prototype); }
inline Instruction iSetClassBase(int class_value, int base_value) {
    return makeABC(Op::SetClassBase, class_value, base_value, 0);
}
inline Instruction iNewObject(int dst, int class_value) { return makeABC(Op::NewObject, dst, class_value, 0); }
inline Instruction iMakePlainObject(int dst) { return makeABC(Op::MakePlainObject, dst, 0, 0); }
inline Instruction iMakeArray(int dst) { return makeABC(Op::MakeArray, dst, 0, 0); }
inline Instruction iArrayAppend(int array, int value) { return makeABC(Op::ArrayAppend, array, value, 0); }
inline Instruction iGetUpvalue(int dst, int upvalue) { return makeABC(Op::GetUpvalue, dst, upvalue, 0); }
inline Instruction iSetUpvalue(int upvalue, int src) { return makeABC(Op::SetUpvalue, upvalue, src, 0); }
inline Instruction iCloseUpvalues(int first) { return makeABC(Op::CloseUpvalues, first, 0, 0); }
inline Instruction iGetGlobal(int dst, int name) { return makeABC(Op::GetGlobal, dst, name, 0); }
inline Instruction iGetGlobalConst(int dst, int name) { return makeABx(Op::GetGlobalConst, dst, name); }
inline Instruction iGetVararg(int dst, int index) { return makeABC(Op::GetVararg, dst, index, 0); }
inline Instruction iCall(int nargs, int target) { return makeABx(Op::Call, nargs, target); }
inline Instruction iCallValue(int base, int function, int nargs) {
    return makeABC(Op::CallValue, base, function, nargs);
}
inline Instruction iCallValueVararg(int base, int function, int fixed_count) {
    return makeABC(Op::CallValueVararg, base, function, fixed_count);
}
inline Instruction iCallValueResults(int function) { return makeABC(Op::CallValueResults, function, 0, 0); }
inline Instruction iCallMemberResults(int result, int name) { return makeABx(Op::CallMemberResults, result, name); }
inline Instruction iPrepareIterator(int iterator, int callable) {
    return makeABC(Op::PrepareIterator, iterator, callable, 0);
}
inline Instruction iCallIterator(int base, int iterator, int callable) {
    return makeABC(Op::CallIterator, base, iterator, callable);
}
inline Instruction iTestNoResults(int base) { return makeABC(Op::TestNoResults, base, 0, 0); }
inline Instruction iAdjustResults(int base, int count) { return makeABC(Op::AdjustResults, base, count, 0); }
inline Instruction iRet(int nret) { return makeABC(Op::Ret, nret, 0, 0); }
inline Instruction iReturnValues(int src, int count) { return makeABC(Op::ReturnValue, src, count, 0); }
inline Instruction iReturnVarargs(int src, int fixed_count) { return makeABC(Op::ReturnVararg, src, fixed_count, 0); }
inline Instruction iReturnCall(int src, int fixed_count) { return makeABC(Op::ReturnCall, src, fixed_count, 0); }
inline Instruction iReturnValue(int src) { return iReturnValues(src, 1); }
inline Instruction iYieldValues(int src, int count) { return makeABC(Op::YieldValue, src, count, 0); }
inline Instruction iYieldVarargs(int src, int fixed_count) { return makeABC(Op::YieldVararg, src, fixed_count, 0); }
inline Instruction iYieldValue(int src) { return iYieldValues(src, 1); }

struct VM;
struct CompiledUnit;

const char* op_name(Op op);
void dump_bytecode(const VM& vm, std::FILE* output = stdout);
void dump_bytecode(const CompiledUnit& unit, std::FILE* output = stdout);

} // namespace alang
