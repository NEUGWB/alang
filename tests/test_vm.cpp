#include "alang/vm.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <limits>
#include <vector>

using namespace alang;

static int c_increment_pair(VM& vm) {
    assert(vm.stack.local(0).is_int());
    const Value incremented(vm.stack.local(0).as_int() + 1);
    vm.stack.set_local(1, incremented);
    return 2;
}

static int c_echo_actual_arguments(VM& vm) {
    std::vector<Value> arguments;
    const std::size_t result_arguments = std::max<std::size_t>(vm.argument_count, 3);
    arguments.reserve(result_arguments);
    for (std::size_t i = 0; i < result_arguments; ++i) {
        arguments.push_back(vm.stack.local(static_cast<int>(i)));
    }

    vm.stack.set_local(0, Value(static_cast<std::int64_t>(vm.argument_count)));
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        vm.stack.set_local(static_cast<int>(i + 1), arguments[i]);
    }
    return static_cast<int>(arguments.size() + 1);
}

// 场景 1：add(a, b) -> a+b，2 个参数，1 个返回值
static void test_call_add() {
    printf("=== add(a, b) : 2 args, 1 return ===\n");
    VM vm;
    vm.constants = {Value((int64_t)10), Value((int64_t)20)};
    vm.code = {
        // 调用者
        iLoadConst(0, 0), // 0: local0 = 10  （调用者自己的局部变量）
        iLoadConst(1, 1), // 1: local1 = 20
        iMove(2, 0),      // 2: arg0 = local0 = 10  （参数放在调用者局部变量上方）
        iMove(3, 1),      // 3: arg1 = local1 = 20
        iCall(2, 6),      // 4: 2 个参数，跳转到指令 6
        iHalt(),          // 5
        // 被调函数 add
        iAdd(0, 0, 1), // 6: local0 = arg0 + arg1 = 30（覆盖 arg0）
        iRet(1),       // 7: 返回 1 个值（local0）
    };
    vm.run();
    if (!vm.error.empty())
        printf("ERROR: %s\n", vm.error.c_str());
    assert(vm.error.empty());
    assert(vm.stack.local(2).as_int() == 30);
    assert(vm.stack.local(0).as_int() == 10);
    assert(vm.stack.local(1).as_int() == 20);
}

// 场景 2：dup2(a) -> a, a*2，1 个参数，2 个返回值
static void test_call_multi_ret() {
    printf("\n=== dup2(a) : 1 arg, 2 returns (a, a*2) ===\n");
    VM vm;
    vm.constants = {Value((int64_t)5), Value((int64_t)2)};
    vm.code = {
        // 调用者
        iLoadConst(0, 0), // 0: local0 = 5
        iMove(1, 0),      // 1: arg0 = 5 放在 local1
        iCall(1, 4),      // 2: 1 个参数，跳转到 4（被调函数入口）
        iHalt(),          // 3
        // 被调函数 dup2
        iLoadConst(1, 1), // 4: local1 = 2
        iMul(1, 0, 1),    // 5: local1 = local0 * 2 = 10
        iRet(2),          // 6: 返回 2 个值：local0=5, local1=10
    };
    vm.run();
    if (!vm.error.empty())
        printf("ERROR: %s\n", vm.error.c_str());
    assert(vm.error.empty());
    assert(vm.stack.local(1).as_int() == 5);
    assert(vm.stack.local(2).as_int() == 10);
}

static void test_conditional_jumps_evaluate_truthiness() {
    VM vm;
    vm.constants = {
        vm.make_string(""),
        vm.make_string("text"),
        Value(static_cast<std::int64_t>(10)),
        Value(static_cast<std::int64_t>(20)),
    };
    vm.code = {
        iLoadConst(0, 0),
        iLoadConst(1, 2),
        iJumpIfFalse(0, 4),
        iLoadConst(1, 3),
        iLoadConst(0, 1),
        iJumpIfTrue(0, 7),
        iLoadConst(1, 3),
        iHalt(),
    };

    vm.run();
    assert(vm.error.empty());
    assert(vm.stack.local(1).as_int() == 10);

    VM invalid_vm;
    invalid_vm.constants = {Value(static_cast<std::int64_t>(1))};
    invalid_vm.code = {
        iLoadConst(0, 0),
        iJumpIfFalse(0, 2),
        iHalt(),
    };
    invalid_vm.run();
    assert(invalid_vm.error.find("number cannot be converted to bool") != std::string::npos);
}

static void test_int64_arithmetic_and_comparison_precision() {
    constexpr std::int64_t exactly_representable = 9007199254740992LL;
    const Value lower(exactly_representable);
    const Value upper(exactly_representable + 1);
    const Value one(static_cast<std::int64_t>(1));
    const char* error = nullptr;

    const Value sum = arith_eval(Op::Add, lower, one, error);
    assert(error == nullptr);
    assert(sum.is_int());
    assert(sum.as_int() == exactly_representable + 1);

    assert(!cmp_eval('=', lower, upper, error).as_bool());
    assert(error == nullptr);
    assert(cmp_eval('<', lower, upper, error).as_bool());
    assert(error == nullptr);

    const Value rounded_float(static_cast<double>(exactly_representable));
    assert(!cmp_eval('=', upper, rounded_float, error).as_bool());
    assert(error == nullptr);
    assert(cmp_eval('>', upper, rounded_float, error).as_bool());
    assert(error == nullptr);

    const Value max_int(std::numeric_limits<std::int64_t>::max());
    const Value rounded_above_max(static_cast<double>(std::numeric_limits<std::int64_t>::max()));
    assert(!cmp_eval('=', max_int, rounded_above_max, error).as_bool());
    assert(error == nullptr);
    assert(cmp_eval('<', max_int, rounded_above_max, error).as_bool());
    assert(error == nullptr);
}

static void test_call_function_value() {
    VM vm;
    vm.constants = {
        vm.make_function(5, 1),
        Value((int64_t)41),
        Value((int64_t)1),
    };
    vm.code = {
        iLoadConst(0, 0),
        iLoadConst(1, 1),
        iMove(2, 1),
        iCallValue(2, 0, 1),
        iHalt(),
        iLoadConst(1, 2),
        iAdd(0, 0, 1),
        iRet(1),
    };

    vm.run();
    assert(vm.error.empty());
    assert(vm.stack.local(2).is_int());
    assert(vm.stack.local(2).as_int() == 42);
}

static Value function_field(VM& vm, const Value& receiver, const char*& out_error) {
    assert(receiver.is_int());
    assert(receiver.as_int() == 40);
    out_error = nullptr;
    return vm.make_function(9, 1);
}

static Value add_method(VM&, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    assert(receiver.is_int());
    assert(argument_count == 1);
    assert(arguments != nullptr && arguments[0].is_int());
    out_error = nullptr;
    return Value(receiver.as_int() + arguments[0].as_int());
}

static const MemberDefinition& test_member_definition(ValueType type) {
    static constexpr FieldDefinition fields[] = {
        {"fun", function_field},
    };
    static constexpr MethodDefinition methods[] = {
        {"add", add_method},
    };
    static constexpr MemberDefinition int_members = {
        fields,
        sizeof(fields) / sizeof(fields[0]),
        methods,
        sizeof(methods) / sizeof(methods[0]),
    };
    return type == ValueType::Int ? int_members : member_definition(type);
}

static void test_function_field_and_receiver_method() {
    VM vm;
    vm.resolve_members = test_member_definition;
    vm.constants = {
        Value((int64_t)40),
        Value((int64_t)2),
        Value((int64_t)1),
    };
    vm.member_sites = {
        {"fun", 1},
        {"add", 1},
    };
    vm.code = {
        iLoadConst(0, 0),     // receiver = 40
        iLoadConst(1, 1),     // argument = 2
        iMove(2, 0),          // base = receiver / return slot
        iMove(3, 1),          // field function argument starts at base+1
        iCallMember(2, 2, 0), // calls field value as fun(2), without receiver
        iMove(4, 0),          // method local[0] = receiver
        iMove(5, 1),          // method local[1] = explicit argument
        iCallMember(4, 4, 1), // method receives receiver 40 without moving arguments
        iHalt(),
        iLoadConst(1, 2), // function field body: argument + 1
        iAdd(0, 0, 1),
        iReturnValue(0),
    };

    vm.run();
    assert(vm.error.empty());
    assert(vm.stack.local(2).as_int() == 3);
    assert(vm.stack.local(4).as_int() == 42);
}

static void test_host_call_api() {
    VM vm;
    vm.code = {
        iAdd(2, 0, 1),
        iReturnValue(2),
    };

    const int function_slot = vm.push_closure(0, 2);
    vm.stack.push(Value((int64_t)10));
    vm.stack.push(Value((int64_t)20));
    vm.stack.push(Value((int64_t)99)); // 与本次调用无关，允许留在调用区间之后
    const bool called = vm.call(function_slot, 2);

    assert(called);
    assert(vm.error.empty());
    assert(vm.stack.size() == 2);
    assert(vm.stack.at(function_slot).is_int());
    assert(vm.stack.at(function_slot).as_int() == 30);
    assert(vm.stack.at(function_slot + 1).is_int());
    assert(vm.stack.at(function_slot + 1).as_int() == 99);
}

static void test_host_call_flexible_arity() {
    VM missing_vm;
    missing_vm.code = {iReturnValues(0, 3)};
    const int missing_function = missing_vm.push_closure(0, 3);
    missing_vm.stack.push(Value((int64_t)10));
    missing_vm.stack.push(Value((int64_t)20));
    assert(missing_vm.call(missing_function, 2));
    assert(missing_vm.error.empty());
    assert(missing_vm.argument_count == 0);
    assert(missing_vm.stack.size() == 3);
    assert(missing_vm.stack.at(0).as_int() == 10);
    assert(missing_vm.stack.at(1).as_int() == 20);
    assert(missing_vm.stack.at(2).is_null());

    VM extra_vm;
    extra_vm.code = {iReturnValues(0, 3)};
    const int extra_function = extra_vm.push_closure(0, 3);
    extra_vm.stack.push(Value((int64_t)10));
    extra_vm.stack.push(Value((int64_t)20));
    extra_vm.stack.push(Value((int64_t)30));
    extra_vm.stack.push(Value((int64_t)40));
    assert(extra_vm.call(extra_function, 4));
    assert(extra_vm.error.empty());
    assert(extra_vm.argument_count == 0);
    assert(extra_vm.stack.size() == 3);
    assert(extra_vm.stack.at(0).as_int() == 10);
    assert(extra_vm.stack.at(1).as_int() == 20);
    assert(extra_vm.stack.at(2).as_int() == 30);
}

static void test_host_call_requires_return() {
    VM vm;
    vm.constants = {Value((int64_t)1)};
    vm.code = {iLoadConst(0, 0)};
    const int function_slot = vm.push_closure(0, 0);
    const bool called = vm.call(function_slot);

    assert(!called);
    assert(vm.error == "host-called function ended without returning");
}

static void test_c_function_call_paths() {
    VM vm;
    Value function = vm.make_c_function(c_increment_pair, 1);
    ClosureObject* closure = function.as_closure();
    assert(function.type == ValueType::CFunction);
    assert(closure->is_c_function());
    assert(closure->c_function == c_increment_pair);

    vm.stack.push(function);
    vm.stack.push(Value((int64_t)41));
    assert(vm.call(0, 1));
    assert(vm.error.empty());
    assert(vm.stack.size() == 2);
    assert(vm.stack.at(0).as_int() == 41);
    assert(vm.stack.at(1).as_int() == 42);

    VM bytecode_vm;
    bytecode_vm.constants = {
        bytecode_vm.make_c_function(c_increment_pair, 1),
        Value((int64_t)7),
    };
    bytecode_vm.code = {
        iLoadConst(0, 0),
        iLoadConst(1, 1),
        iMove(2, 1),
        iCallValue(2, 0, 1),
        iAdjustResults(2, 2),
        iHalt(),
    };
    bytecode_vm.run();
    assert(bytecode_vm.error.empty());
    assert(bytecode_vm.stack.local(2).as_int() == 7);
    assert(bytecode_vm.stack.local(3).as_int() == 8);
}

static void test_c_function_actual_argument_count() {
    VM missing_vm;
    missing_vm.stack.push(missing_vm.make_c_function(c_echo_actual_arguments, 3));
    missing_vm.stack.push(Value((int64_t)10));
    missing_vm.stack.push(Value((int64_t)20));
    assert(missing_vm.call(0, 2));
    assert(missing_vm.error.empty());
    assert(missing_vm.argument_count == 0);
    assert(missing_vm.stack.size() == 4);
    assert(missing_vm.stack.at(0).as_int() == 2);
    assert(missing_vm.stack.at(1).as_int() == 10);
    assert(missing_vm.stack.at(2).as_int() == 20);
    assert(missing_vm.stack.at(3).is_null());

    VM extra_vm;
    extra_vm.stack.push(extra_vm.make_c_function(c_echo_actual_arguments, 3));
    extra_vm.stack.push(Value((int64_t)10));
    extra_vm.stack.push(Value((int64_t)20));
    extra_vm.stack.push(Value((int64_t)30));
    extra_vm.stack.push(Value((int64_t)40));
    assert(extra_vm.call(0, 4));
    assert(extra_vm.error.empty());
    assert(extra_vm.argument_count == 0);
    assert(extra_vm.stack.size() == 5);
    assert(extra_vm.stack.at(0).as_int() == 4);
    assert(extra_vm.stack.at(1).as_int() == 10);
    assert(extra_vm.stack.at(2).as_int() == 20);
    assert(extra_vm.stack.at(3).as_int() == 30);
    assert(extra_vm.stack.at(4).as_int() == 40);
}

static void test_closure_temporary_root_during_upvalue_allocation() {
    VM vm;
    vm.code = {iHalt()};
    vm.stack.push(Value(static_cast<std::int64_t>(42)));

    FunctionPrototype& prototype = vm.function_prototypes.front();
    vm.function_prototypes.emplace_back();
    assert(&prototype == &vm.function_prototypes.front());
    assert(&vm.code == &prototype.code);
    prototype.entry = 0;
    prototype.upvalues.push_back({true, 0});

    vm.gc.set_next_collection(vm.gc.allocated_bytes() + sizeof(ClosureObject));
    ClosureObject* closure = vm.instantiate_closure(vm.host_unit, 0, "test closure");
    assert(closure != nullptr);
    assert(vm.error.empty());
    assert(closure->upvalues.size() == 1);

    vm.stack.push(Value::from_function(closure));
    vm.gc.collect();
    assert(vm.stack.at(1).as_closure() == closure);
    assert(closure->upvalues[0]->is_open());
}

int main() {
    test_call_add();
    test_call_multi_ret();
    test_conditional_jumps_evaluate_truthiness();
    test_int64_arithmetic_and_comparison_precision();
    test_call_function_value();
    test_function_field_and_receiver_method();
    test_host_call_api();
    test_host_call_flexible_arity();
    test_host_call_requires_return();
    test_c_function_call_paths();
    test_c_function_actual_argument_count();
    test_closure_temporary_root_during_upvalue_allocation();
    return 0;
}
