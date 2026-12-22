#pragma once

#include "alang/gc.h"
#include "alang/stack.h"
#include "alang/thread.h"
#include "alang/value.h"

#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace alang {

inline constexpr char VERSION_GLOBAL_NAME[] = "__version__";
inline constexpr char PRINT_GLOBAL_NAME[] = "print";
inline constexpr char CALL_GLOBAL_NAME[] = "call";

int builtin_print(VM& vm);

std::string version_string();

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
// K 在 iABC/iABx 中预留给以后区分寄存器与常量操作数，当前始终为 0。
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
    CallMember,       // iABC  A,B,C  : call local[A][local[B]] with C arguments
    CallMemberVararg, // iABC A,B,C : call member with C fixed arguments followed by ...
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
    Halt,             // iABC         : 停止执行
};

static_assert(POS_OP + SIZE_OP == 32, "instruction fields must fill 32 bits");
static_assert(static_cast<Instruction>(Op::Halt) < (1u << SIZE_OP), "opcode field is too small");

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

// ---- 解码 ----
inline Op GET_OP(Instruction i) { return static_cast<Op>((i & MASK_OP) >> POS_OP); }
inline int GET_A(Instruction i) { return static_cast<uint8_t>(i >> POS_A); }
inline int GET_B(Instruction i) { return static_cast<uint8_t>(i >> POS_B); }
inline int GET_C(Instruction i) { return static_cast<uint8_t>(i); }
inline int GET_Bx(Instruction i) { return static_cast<int>(i & MASK_Bx); }
inline int GET_Ax(Instruction i) { return static_cast<int>(i & MASK_Ax); }

// ---- 指令工厂（便于手写字节码） ----
inline Instruction iMove(int dst, int src) { return makeABC(Op::Move, dst, src, 0); }
inline Instruction iLoadConst(int dst, int kidx) { return makeABx(Op::LoadConst, dst, kidx); }
inline Instruction iLoadInt(int dst, int value) { return makeABx(Op::LoadInt, dst, value); }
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
inline Instruction iCallMemberVararg(int base, int name, int fixed_count) {
    return makeABC(Op::CallMemberVararg, base, name, fixed_count);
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
inline Instruction iMakeClosure(int dst, int prototype) { return makeABx(Op::MakeClosure, dst, prototype); }
inline Instruction iMakeClass(int dst, int prototype) { return makeABx(Op::MakeClass, dst, prototype); }
inline Instruction iSetClassBase(int class_value, int base_value) {
    return makeABC(Op::SetClassBase, class_value, base_value, 0);
}
inline Instruction iNewObject(int dst, int class_value) { return makeABC(Op::NewObject, dst, class_value, 0); }
inline Instruction iMakePlainObject(int dst) { return makeABC(Op::MakePlainObject, dst, 0, 0); }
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
inline Instruction iReturnValue(int src) { return iReturnValues(src, 1); }
inline Instruction iYieldValues(int src, int count) { return makeABC(Op::YieldValue, src, count, 0); }
inline Instruction iYieldVarargs(int src, int fixed_count) { return makeABC(Op::YieldVararg, src, fixed_count, 0); }
inline Instruction iYieldValue(int src) { return iYieldValues(src, 1); }
inline Instruction iHalt() { return makeABC(Op::Halt, 0, 0, 0); }

// ============================================================================
// 调试：打印一个 Value
// ============================================================================
std::string value_text(const Value& v);

std::string print_text(const Value& value);

Value bool_eval(const Value& value, const char*& out_error);

struct UpvalueDescriptor {
    bool from_local; // true: 父函数 local；false: 父函数 upvalue
    std::uint16_t index;
    StringValue name;
};

struct LocalDebugInfo {
    StringValue name;
    std::uint32_t slot{0};
    std::uint32_t start_pc{0};
    std::uint32_t end_pc{0};
    std::uint32_t scope_depth{0};
};

struct FunctionPrototype {
    StringValue name;
    std::uint64_t entry{0};
    std::size_t arity{0};
    // Hand-written bytecode keeps the full register window by default.
    // Compiler-produced prototypes overwrite this with their measured peak.
    std::size_t stack_size{static_cast<std::size_t>(MASK_A) + 1};
    std::vector<UpvalueDescriptor> upvalues;
    bool variadic{false};
    std::vector<Instruction> code;
    std::vector<std::uint32_t> lines;
    std::vector<LocalDebugInfo> locals;
    std::vector<Value> constants;
};

struct ClassMethodPrototype {
    StringValue name;
    std::size_t function_prototype;
};

struct ClassPrototype {
    StringValue name;
    std::vector<ClassMethodPrototype> methods;
};

struct CompiledUnit final : Object {
    StringValue source_name;

    // Appending nested prototypes must not move prototype 0: VM's handwritten
    // bytecode compatibility fields reference its code and lookup tables.
    std::deque<FunctionPrototype> function_prototypes;
    std::vector<ClassPrototype> class_prototypes;

    // Prototype 0 is the root chunk function. Nested functions use later slots.
    CompiledUnit() : function_prototypes(1) {}

    void trace(GarbageCollector& collector) override;
};

// ============================================================================
// 虚拟机持有 GC、globals 和共享字节码元数据；栈、帧、ip 与错误属于 Thread。
// ============================================================================
struct VM {
    friend class GarbageCollector;

    // Declared before every root container so it is destroyed last.
    GarbageCollector gc;
    CompiledUnit* host_unit;
    // Handwritten bytecode uses a permanent unit. Source compilation creates
    // a separate garbage-collected unit for every chunk.
    std::vector<Instruction>& code;
    std::vector<Value>& constants;
    std::deque<FunctionPrototype>& function_prototypes;
    std::vector<ClassPrototype>& class_prototypes;
    ValueFields globals;
    ClassObject* null_class{nullptr};
    ClassObject* bool_class{nullptr};
    ClassObject* int_class{nullptr};
    ClassObject* float_class{nullptr};
    ClassObject* function_class{nullptr};
    ClassObject* c_function_class{nullptr};
    ClassObject* string_class{nullptr};
    ClassObject* class_class{nullptr};
    ClassObject* object_class{nullptr};
    ClassObject* thread_class{nullptr};
    ClassObject* error_class{nullptr};
    Thread* main_thread{nullptr};

private:
    Thread* active_thread{nullptr};
    std::vector<const Value*> host_roots;
    std::vector<Value> retained_host_values;
    std::size_t next_string_source{1};
    std::FILE* input_file{stdin};
    std::FILE* output_file{stdout};
    std::FILE* error_file{stderr};

    bool invoke_metamethod(const Value& callable, MetaMethod metamethod, std::string_view operation_kind,
        const Value* arguments, int argument_count, Value& result);

    bool invoke_binary_metamethod(MetaMethod metamethod, std::string_view operation_kind, const Value& lhs,
        const Value& rhs, Value& result, bool& found);

    bool invoke_unary_metamethod(MetaMethod metamethod, std::string_view operation_kind, const Value& operand,
        Value& result, bool& found);

    template <Op operation, auto IntegerOperation, auto FloatingOperation>
    bool arithmetic_impl(const Value& lhs, const Value& rhs, Value& result);

    template <Op operation, auto IntegerOperation, auto FloatingOperation>
    bool execute_arithmetic_instruction(Stack& stack, int& ip, Instruction instruction);

    template <Op operation> bool bitwise_impl(const Value& lhs, const Value& rhs, Value& result);

    template <Op operation> bool execute_bitwise_instruction(Stack& stack, int& ip, Instruction instruction);

    template <Op operation> bool unary_impl(const Value& operand, Value& result);

    template <Op operation> bool execute_unary_instruction(Stack& stack, int& ip, Instruction instruction);

    template <Op operation> bool compare_impl(const Value& lhs, const Value& rhs, Value& result);

    template <Op operation> bool execute_comparison_instruction(Stack& stack, int& ip, Instruction instruction);

public:
    VM();
    VM(const VM&) = delete;
    VM& operator=(const VM&) = delete;

    ~VM();

    Thread* current_thread() noexcept { return active_thread; }

    const Thread* current_thread() const noexcept { return active_thread; }

    std::FILE* input() const noexcept { return input_file; }

    std::FILE* output() const noexcept { return output_file; }

    std::FILE* error_output() const noexcept { return error_file; }

    void set_input(std::FILE* file);

    void set_output(std::FILE* file);

    void set_error_output(std::FILE* file);

    template <typename T, typename... Args>
    typename std::enable_if<std::is_base_of<Object, T>::value, T*>::type allocate(Args&&... args) {
        return gc.allocate<T>(std::forward<Args>(args)...);
    }

    template <typename T, typename... Args>
    typename std::enable_if<std::is_base_of<Object, T>::value, T*>::type allocate_extra(std::size_t extra_size,
        Args&&... args) {
        return gc.allocate_extra<T>(extra_size, std::forward<Args>(args)...);
    }

    Value make_string(std::string_view string);

    StringValue make_string_value(std::string_view string);

    Value make_function(std::uint64_t entry, std::size_t arity = 0, bool variadic = false) {
        return Value::from_function(allocate_extra<ClosureObject>(0, host_unit, 0, entry, arity, variadic, 0));
    }

    Value make_function(CompiledUnit* unit, std::size_t function, std::uint64_t entry = 0);

    Value make_c_function(CFunction function, std::size_t arity = 0) {
        return Value::from_function(allocate_extra<ClosureObject>(0, function, arity));
    }

    // Create a CFunction closure with closed captures. The captures are copied
    // into GC-managed UpvalueObjects and are available through the current
    // thread's current_closure().
    Value make_c_function(CFunction function, std::size_t arity, const Value* captures, std::size_t capture_count);

    ClassObject* make_class(const StringValue& name, bool newable = true);

    ClassObject* type_of(const Value& value) const noexcept;

    bool is_instance_of(const Value& value, const ClassObject* class_value) const noexcept;

    const Value* find_global_value(const StringValue& name) const { return find_value_field(globals, name); }

    const Value* find_global(std::string_view name) const { return find_value_field(globals, name); }

    void define_global(std::string_view name, const Value& value);

    int loadstring(std::string_view source, std::string_view source_name = {});

    int loadfile(std::string_view filename);

    ErrorObject* make_error(std::string_view message);

    ErrorObject* make_error(const Thread& thread, std::string_view message);

    void attach_error_trace(ErrorObject& error, const Thread& thread, int instruction) const;

    bool is_error(const Value& value) const noexcept;

    void add_host_root(const Value* value);

    void remove_host_root(const Value* value) noexcept;

    void retain_host_value(const Value& value);

    void release_host_value(const Value& value) noexcept;

    void release_all_host_values() noexcept { retained_host_values.clear(); }

    Thread* create_thread(ClosureObject* closure);

    Thread* create_thread(const Value& function) {
        return function.is_function() ? create_thread(function.as_closure()) : nullptr;
    }

    UpvalueObject* capture_upvalue(std::size_t stack_index);

    const Value& read_upvalue(const UpvalueObject& upvalue) {
        return upvalue.is_open() ? upvalue.open.thread->stack.at(static_cast<int>(upvalue.open.stack_index))
                                 : upvalue.closed;
    }

    void write_upvalue(UpvalueObject& upvalue, const Value& value) {
        if (upvalue.is_open()) {
            upvalue.open.thread->stack.set_at(static_cast<int>(upvalue.open.stack_index), value);
        } else {
            upvalue.set_closed(value);
        }
    }

    void close_upvalues(std::size_t first_stack_index);

    void close_upvalues(Thread& thread, std::size_t first_stack_index);

    ClosureObject* instantiate_closure(CompiledUnit* unit, std::size_t function);

    bool begin_code_call(Thread& thread, int base, int return_slot, int nargs, ClosureObject* closure);

    bool begin_c_function_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs);

    bool begin_closure_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs);

    bool begin_value_call(Thread& thread, int base, int return_slot, const Value& callee, int nargs);

    void move_stack_values(Thread& thread, int source, int destination, int count);

    void finish_code_return(Thread& thread, int source, int count);

    void finish_code_vararg_return(Thread& thread, int source, int fixed_count);

    void unwind_calls(std::size_t call_depth);

    void run_until(std::size_t call_depth);

    int push_closure(std::uint64_t entry, std::size_t arity = 0, bool variadic = false);

    int push_compiled_closure(CompiledUnit* unit, std::size_t function, std::uint64_t entry = 0);

    // 调用宿主栈上的函数值。参数紧跟函数，但调用区间不必位于栈顶；
    // 调用完成后，函数和参数会被实际返回值替换，后面的值保持不变。
    // 因此多个 compile 结果可以同时留在栈上，并按任意顺序调用。
    bool call(int function_slot, int nargs = 0);

    // Called only by a running CFunction. The callable and its arguments must form the top stack range.
    // On success that range is replaced by every actual return value.
    // On a C++ exception the range is removed and the caller frame is restored before rethrowing.
    bool call_from_c_function(int function_slot, int nargs, int& result_count);

    // Resolve the same callable iterator protocol used by `for ... in ...`.
    // `iterator` retains the state value and `callable` is the closure invoked
    // for each step. Iterator factories are called synchronously.
    bool prepare_iterator(const Value& iterable, Value& iterator, Value& callable);

    // Apply the same field/method and __get/__set rules as script member
    // access. These helpers may synchronously execute script metamethods.
    bool get_member(const Value& receiver, const Value& key, Value& result);

    bool set_member(const Value& receiver, const Value& key, const Value& value);

    // Shared by bytecode and embedding member calls; may invoke __get.
    // A declared method slot injects receiver, including field overrides.
    bool resolve_member_call(const Value& receiver, const StringValue& name, Value& callable, bool& pass_receiver);

    // Evaluate a comparison using Object binary metamethods when present, then
    // fall back to the built-in numeric, string, and identity comparison rules.
    bool compare(Op op, const Value& lhs, const Value& rhs, Value& result);

    // Evaluate arithmetic using the built-in numeric fast path or an Object
    // binary metamethod when either operand is an Object instance.
    bool arithmetic(Op op, const Value& lhs, const Value& rhs, Value& result);

    // Evaluate integer bitwise and unary operations using the same built-in
    // and Object metamethod rules as bytecode instructions.
    bool bitwise(Op op, const Value& lhs, const Value& rhs, Value& result);

    bool unary(Op op, const Value& operand, Value& result);

    // Run a fresh thread to completion. On success its return values are
    // appended to the caller thread's stack and result_count reports how many.
    // A runtime failure remains in thread.error and does not overwrite the
    // caller thread's error.
    bool run(Thread* thread, int& result_count);

    void run();
};

// CFunction ABI：命名参数位于当前帧 local[0..arity)，缺少的参数为 null；
// argument_count 保存实际实参数量。返回值由函数写入 local[0..result_count)，
// C++ 返回值是结果数量。

const char* op_name(Op op);

void dump_bytecode(const VM& vm, std::FILE* output = stdout);

void dump_bytecode(const CompiledUnit& unit, std::FILE* output = stdout);

} // namespace alang
