#include "vm.h"
#include <cassert>
#include <cstdio>

using namespace alang;

// 场景 1：add(a, b) -> a+b，2 个参数，1 个返回值
static void test_call_add() {
    printf("=== add(a, b) : 2 args, 1 return ===\n");
    VM vm;
    vm.constants = { Value((int64_t)10), Value((int64_t)20) };
    vm.code = {
        // 调用者
        iLoadConst(0, 0),     // 0: local0 = 10  （调用者自己的局部变量）
        iLoadConst(1, 1),     // 1: local1 = 20
        iMove(2, 0),          // 2: arg0 = local0 = 10  （参数放在调用者局部变量上方）
        iMove(3, 1),          // 3: arg1 = local1 = 20
        iCall(2, 9),          // 4: 2 个参数，跳转到指令 9
        iPrintLocal(2),       // 5: 打印返回值（在原参数位置 local2） -> 30
        iPrintLocal(0),       // 6: 调用者 local0 仍为 10（未被破坏）
        iPrintLocal(1),       // 7: 调用者 local1 仍为 20
        iHalt(),              // 8
        // 被调函数 add
        iAdd(0, 0, 1),        // 9: local0 = arg0 + arg1 = 30（覆盖 arg0）
        iRet(1),              // 10: 返回 1 个值（local0）
    };
    vm.run();
    if (!vm.error.empty()) printf("ERROR: %s\n", vm.error.c_str());
}

// 场景 2：dup2(a) -> a, a*2，1 个参数，2 个返回值
static void test_call_multi_ret() {
    printf("\n=== dup2(a) : 1 arg, 2 returns (a, a*2) ===\n");
    VM vm;
    vm.constants = { Value((int64_t)5), Value((int64_t)2) };
    vm.code = {
        // 调用者
        iLoadConst(0, 0),     // 0: local0 = 5
        iMove(1, 0),          // 1: arg0 = 5 放在 local1
        iCall(1, 7),          // 2: 1 个参数，跳转到 7（被调函数入口）
        iPrintLocal(1),       // 3: 返回值 0 = 5
        iPrintLocal(2),       // 4: 返回值 1 = 10
        iPrintLocal(0),       // 5: 调用者 local0 仍为 5
        iHalt(),              // 6
        // 被调函数 dup2
        iLoadConst(1, 1),     // 7: local1 = 2
        iMul(1, 0, 1),        // 8: local1 = local0 * 2 = 10
        iRet(2),              // 9: 返回 2 个值：local0=5, local1=10
    };
    vm.run();
    if (!vm.error.empty()) printf("ERROR: %s\n", vm.error.c_str());
}

static void test_call_function_value() {
    VM vm;
    vm.constants = {
        Value::from_function(6, 1),
        Value((int64_t)41),
        Value((int64_t)1),
    };
    vm.code = {
        iLoadConst(0, 0),
        iLoadConst(1, 1),
        iMove(2, 1),
        iCallValue(2, 0, 1),
        iPrintLocal(2),
        iHalt(),
        iLoadConst(1, 2),
        iAdd(0, 0, 1),
        iRet(1),
    };

    vm.run();
    assert(vm.error.empty());
    assert(vm.stack.local(2).is_int());
    assert(vm.stack.local(2).as_int() == 42);
    assert(vm.debug_output.size() == 1);
    assert(vm.debug_output[0] == "type=int 42");
}

static Value function_field(
    const Value& receiver,
    const char*& out_error) {
    assert(receiver.is_int());
    assert(receiver.as_int() == 40);
    out_error = nullptr;
    return Value::from_function(11, 1);
}

static Value add_method(
    const Value& receiver,
    const Value* arguments,
    std::size_t argument_count,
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
        fields, sizeof(fields) / sizeof(fields[0]),
        methods, sizeof(methods) / sizeof(methods[0]),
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
        iLoadConst(0, 0),       // receiver = 40
        iLoadConst(1, 1),       // argument = 2
        iMove(2, 0),            // base = receiver / return slot
        iMove(3, 1),            // field function argument starts at base+1
        iCallMember(2, 2, 0),   // calls field value as fun(2), without receiver
        iPrintLocal(2),         // 3
        iMove(4, 0),            // method local[0] = receiver
        iMove(5, 1),            // method local[1] = explicit argument
        iCallMember(4, 4, 1),   // method receives receiver 40 without moving arguments
        iPrintLocal(4),         // 42
        iHalt(),
        iLoadConst(1, 2),       // function field body: argument + 1
        iAdd(0, 0, 1),
        iReturnValue(0),
    };

    vm.run();
    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "type=int 3",
        "type=int 42",
    };
    assert(vm.debug_output == expected);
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

static void test_host_call_requires_return() {
    VM vm;
    vm.constants = {Value((int64_t)1)};
    vm.code = {iLoadConst(0, 0)};
    const int function_slot = vm.push_closure(0, 0);
    const bool called = vm.call(function_slot);

    assert(!called);
    assert(vm.error == "host-called function ended without returning");
}

int main() {
    test_call_add();
    test_call_multi_ret();
    test_call_function_value();
    test_function_field_and_receiver_method();
    test_host_call_api();
    test_host_call_requires_return();
    return 0;
}
