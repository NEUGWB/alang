#include "alang/vm.h"
#include "alang/slot_buffer_object.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

using namespace alang;

static_assert(!std::is_default_constructible<Value>::value);

static int c_collect_with_active_stack(VM& vm) {
    Stack& stack = vm.current_thread()->stack;
    const int capacity = stack.capacity();
    vm.gc.collect();
    assert(stack.capacity() == capacity);
    return 0;
}

static void test_gc_threshold_and_global() {
    VM vm;
    assert(vm.find_global(GC_GLOBAL_NAME) != nullptr);
    vm.gc.collect();
    const std::size_t baseline = vm.gc.object_count();
    constexpr std::size_t initial_threshold = 1024 * 1024;

    vm.gc.set_next_collection(initial_threshold * 16);
    for (std::size_t expected = initial_threshold * 8; expected >= initial_threshold;
         expected /= 2) {
        vm.gc.collect();
        assert(vm.gc.next_collection() == expected);
        if (expected == initial_threshold) {
            break;
        }
    }
    vm.gc.collect();
    assert(vm.gc.next_collection() == initial_threshold);

    vm.current_thread()->stack.push(vm.make_string(std::string(700000, 'x')));
    vm.gc.collect();
    assert(vm.gc.next_collection() == initial_threshold * 2);
    vm.gc.collect();
    assert(vm.gc.next_collection() == initial_threshold * 2);
    vm.current_thread()->stack.truncate(0);
    vm.gc.collect();
    assert(vm.gc.next_collection() == initial_threshold);

    vm.allocate<PlainObject>();
    assert(vm.gc.object_count() == baseline + 1);
    vm.current_thread()->stack.push(*vm.find_global(GC_GLOBAL_NAME));
    assert(vm.call(0, 0));
    assert(vm.gc.object_count() == baseline);
    vm.current_thread()->stack.truncate(0);

    const int chunk = vm.loadstring("var value = { .message: 'alive' }; gc(); return value.message");
    assert(vm.call(chunk));
    assert(vm.current_thread()->stack.at(0).as_string_view() == "alive");
}

static void test_gc_large_allocation_threshold() {
    VM vm;
    vm.gc.collect();
    constexpr std::size_t initial_threshold = 1024 * 1024;
    vm.gc.set_next_collection(initial_threshold);

    const Value large = vm.make_string(std::string(initial_threshold * 3, 'x'));
    auto large_root = vm.gc.root(large);
    const std::size_t threshold = vm.gc.next_collection();
    assert(threshold >= vm.gc.allocated_bytes() + sizeof(PlainObject));

    // Without the incoming-allocation adjustment, this allocation collects
    // again despite no objects becoming unreachable in between.
    vm.allocate<PlainObject>();
    assert(vm.gc.next_collection() == threshold);
}

static void test_linked_temporary_roots() {
    VM vm;
    auto* buffer = vm.allocate_extra<SlotBufferObject<Value>>(SlotBufferObject<Value>::extra_size(1), 1);
    buffer->push_back(Value(42));

    {
        auto root = vm.gc.root(buffer);
        Object* batch[] = {buffer, nullptr, buffer};
        {
            auto batch_root = vm.gc.root(batch, 3);
            assert(buffer->root_count == 3);
            vm.gc.release_linked(buffer);
            vm.gc.collect();
            assert(vm.gc.owns(buffer));
        }
        assert(buffer->root_count == 1);
        vm.gc.release_linked(buffer);
        assert(vm.gc.owns(buffer));
    }

    assert(buffer->root_count == 0);
    vm.gc.release_linked(buffer);
    assert(!vm.gc.owns(buffer));
}

static void test_slot_buffer_storage() {
    SlotBuffer<int, 2> slots;
    assert(slots.empty());
    assert(slots.capacity() == 0);

    slots.push_back(10);
    slots.push_back(20);
    const int capacity = slots.capacity();
    slots.push_back(slots[0]);
    assert(slots.capacity() > capacity);
    assert(slots.size() == 3);
    assert(slots[0] == 10);
    assert(slots[1] == 20);
    assert(slots[2] == 10);

    slots.pop_back();
    assert(slots.back() == 20);
    slots.erase(0, 1);
    assert(slots.size() == 1);
    assert(slots[0] == 20);
    slots.truncate(0);
    assert(slots.empty());
}

static void test_stack_storage() {
    Stack stack;
    stack.ensure(127);
    assert(stack.capacity() >= 128);
    assert(stack.size() == 0);

    bool rejected_read = false;
    try {
        (void)stack.local(0);
    } catch (const std::out_of_range&) {
        rejected_read = true;
    }
    assert(rejected_read);

    stack.set_at(2, Value(static_cast<std::int64_t>(7)));
    assert(stack.size() == 3);
    assert(stack.at(0).is_null());
    assert(stack.at(1).is_null());
    assert(stack.at(2).as_int() == 7);
    stack.truncate(0);

    stack.push(Value(static_cast<std::int64_t>(1)));
    stack.push(Value(static_cast<std::int64_t>(2)));
    const int capacity = stack.capacity();
    stack.truncate(1);
    assert(stack.size() == 1);
    assert(stack.capacity() == capacity);
    stack.set_at(1, Value(static_cast<std::int64_t>(3)));
    assert(stack.size() == 2);
    assert(stack.at(1).as_int() == 3);

    stack.truncate(0);
    assert(stack.capacity() == capacity);

    Stack aliasing_stack;
    aliasing_stack.push(Value(static_cast<std::int64_t>(42)));
    aliasing_stack.set_at(128, aliasing_stack.at(0));
    assert(aliasing_stack.at(0).as_int() == 42);
    assert(aliasing_stack.at(127).is_null());
    assert(aliasing_stack.at(128).as_int() == 42);

    VM vm;
    Stack& vm_stack = vm.current_thread()->stack;
    vm_stack.ensure(511);
    const int reserved = vm_stack.capacity();
    vm_stack.push(vm.make_c_function(c_collect_with_active_stack, 0));
    assert(vm.call(0));
    assert(vm_stack.capacity() == reserved);
    vm.gc.collect();
    assert(vm_stack.capacity() == reserved);
}

static int c_increment_pair(VM& vm) {
    assert(vm.current_thread()->stack.local(0).is_int());
    const Value incremented(vm.current_thread()->stack.local(0).as_int() + 1);
    vm.current_thread()->stack.set_local(1, incremented);
    return 2;
}

static int c_echo_actual_arguments(VM& vm) {
    std::vector<Value> arguments;
    const std::size_t result_arguments = std::max<std::size_t>(vm.current_thread()->argument_count(), 3);
    arguments.reserve(result_arguments);
    for (std::size_t i = 0; i < result_arguments; ++i) {
        arguments.push_back(vm.current_thread()->stack.local(static_cast<int>(i)));
    }

    vm.current_thread()->stack.set_local(0, Value(static_cast<std::int64_t>(vm.current_thread()->argument_count())));
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        vm.current_thread()->stack.set_local(static_cast<int>(i + 1), arguments[i]);
    }
    return static_cast<int>(arguments.size() + 1);
}

static int c_call_bytecode(VM& vm) {
    Thread& thread = *vm.current_thread();
    ClosureObject* closure = thread.current_closure();
    const std::size_t argument_count = thread.argument_count();
    assert(closure != nullptr && closure->is_c_function());
    assert(argument_count == 2);

    const int function_slot = thread.stack.size();
    thread.stack.push(thread.stack.local(0));
    thread.stack.push(thread.stack.local(1));
    int result_count = 0;
    if (!vm.call_from_c_function(function_slot, 1, result_count)) {
        return 0;
    }

    assert(result_count == 1);
    assert(thread.current_closure() == closure);
    assert(thread.argument_count() == argument_count);
    thread.stack.set_local(0, thread.stack.at(function_slot));
    return 1;
}

static void test_instruction_layout() {
    constexpr Op extended_opcode = static_cast<Op>(100);
    const Instruction extended = makeABC(extended_opcode, 1, 2, 3);
    assert(GET_OP(extended) == extended_opcode);

    const Instruction abc = makeABC(Op::Ge, 0x12, 0x34, 0x56);
    assert(GET_OP(abc) == Op::Ge);
    assert((abc & MASK_K) == 0);
    assert(GET_A(abc) == 0x12);
    assert(GET_B(abc) == 0x34);
    assert(GET_C(abc) == 0x56);

    const Instruction value_vararg = iCallValueVararg(1, 2, 3);
    assert(GET_OP(value_vararg) == Op::CallValueVararg);
    assert((value_vararg & MASK_K) == 0);
    const Instruction member_vararg = iCallMemberVararg(4, 5, 6);
    assert(GET_OP(member_vararg) == Op::CallMemberVararg);
    assert((member_vararg & MASK_K) == 0);

    const Instruction abx = makeABx(Op::LoadConst, 0xAB, 0xCDEF);
    assert(GET_OP(abx) == Op::LoadConst);
    assert((abx & MASK_K) == 0);
    assert(GET_A(abx) == 0xAB);
    assert(GET_Bx(abx) == 0xCDEF);

    const Instruction positive_int = iLoadInt(0x12, MASK_Bx);
    assert(GET_OP(positive_int) == Op::LoadInt);
    assert(GET_A(positive_int) == 0x12);
    assert(GET_Bx(positive_int) == MASK_Bx);

    const Instruction ax = iJump(0x1ABCDEF);
    assert(GET_OP(ax) == Op::Jump);
    assert(GET_Ax(ax) == 0x1ABCDEF);

    VM immediate_vm;
    immediate_vm.function_prototypes.front().stack_size = 0x13;
    immediate_vm.code = {
        positive_int,
        iHalt(),
    };
    immediate_vm.run();
    assert(immediate_vm.current_thread()->error.empty());
    assert(immediate_vm.current_thread()->stack.local(0x12).as_int() == MASK_Bx);
}

static void test_call_add() {
    printf("=== add(a, b) : 2 args, 1 return ===\n");
    VM vm;
    vm.constants = {Value::null(), Value((int64_t)10), Value((int64_t)20)};
    vm.code = {
        iLoadConst(0, 0),
        iLoadConst(1, 1),
        iLoadConst(2, 2),
        iMove(3, 1),
        iMove(4, 2),
        iCallValue(3, 0, 2),
        iAdjustResults(3, 1),
        iHalt(),
        iAdd(2, 0, 1),
        iReturnValue(2),
    };
    vm.constants[0] = vm.make_function(8, 2);
    vm.run();
    if (!vm.current_thread()->error.empty()) {
        const std::string trace = vm.current_thread()->error.trace_text();
        printf("ERROR: %s\n", trace.c_str());
    }
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(3).as_int() == 30);
    assert(vm.current_thread()->stack.local(1).as_int() == 10);
    assert(vm.current_thread()->stack.local(2).as_int() == 20);
}

static void test_call_multi_ret() {
    printf("\n=== dup2(a) : 1 arg, 2 returns (a, a*2) ===\n");
    VM vm;
    vm.constants = {Value::null(), Value((int64_t)5), Value((int64_t)2)};
    vm.code = {
        iLoadConst(0, 0),
        iLoadConst(1, 1),
        iMove(2, 1),
        iCallValue(2, 0, 1),
        iAdjustResults(2, 2),
        iHalt(),
        iLoadConst(1, 2),
        iMul(1, 0, 1),
        iReturnValues(0, 2),
    };
    vm.constants[0] = vm.make_function(6, 1);
    vm.run();
    if (!vm.current_thread()->error.empty()) {
        const std::string trace = vm.current_thread()->error.trace_text();
        printf("ERROR: %s\n", trace.c_str());
    }
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(2).as_int() == 5);
    assert(vm.current_thread()->stack.local(3).as_int() == 10);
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
        iTestFalse(0),
        iJump(5),
        iLoadConst(1, 3),
        iLoadConst(0, 1),
        iTestTrue(0),
        iJump(9),
        iLoadConst(1, 3),
        iHalt(),
    };

    vm.run();
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(1).as_int() == 10);

    VM invalid_vm;
    invalid_vm.constants = {Value(static_cast<std::int64_t>(1))};
    invalid_vm.code = {
        iLoadConst(0, 0),
        iTestFalse(0),
        iJump(3),
        iHalt(),
    };
    invalid_vm.run();
    assert(invalid_vm.current_thread()->error.trace_text().find("number cannot be converted to bool") !=
           std::string::npos);
}

static void test_int64_arithmetic_and_comparison_precision() {
    constexpr std::int64_t exactly_representable = 9007199254740992LL;
    const Value lower(exactly_representable);
    const Value upper(exactly_representable + 1);
    const Value one(static_cast<std::int64_t>(1));

    VM vm;
    Value sum = Value::null();
    assert(vm.arithmetic(Op::Add, lower, one, sum));
    assert(sum.is_int());
    assert(sum.as_int() == exactly_representable + 1);

    Value comparison = Value::null();
    assert(vm.compare(Op::Eq, lower, upper, comparison));
    assert(!comparison.as_bool());
    assert(vm.compare(Op::Lt, lower, upper, comparison));
    assert(comparison.as_bool());

    const Value rounded_float(static_cast<double>(exactly_representable));
    assert(vm.compare(Op::Eq, upper, rounded_float, comparison));
    assert(!comparison.as_bool());
    assert(vm.compare(Op::Gt, upper, rounded_float, comparison));
    assert(comparison.as_bool());

    const Value max_int(std::numeric_limits<std::int64_t>::max());
    const Value rounded_above_max(static_cast<double>(std::numeric_limits<std::int64_t>::max()));
    assert(vm.compare(Op::Eq, max_int, rounded_above_max, comparison));
    assert(!comparison.as_bool());
    assert(vm.compare(Op::Lt, max_int, rounded_above_max, comparison));
    assert(comparison.as_bool());
}

static void test_call_function_value() {
    VM vm;
    vm.constants = {Value::null(), Value((int64_t)41), Value((int64_t)1)};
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
    vm.constants[0] = vm.make_function(5, 1);

    vm.run();
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(2).is_int());
    assert(vm.current_thread()->stack.local(2).as_int() == 42);
}

static int native_add_method(VM& vm) {
    Thread& thread = *vm.current_thread();
    assert(thread.argument_count() == 2);
    assert(thread.stack.local(0).is_int());
    assert(thread.stack.local(1).is_int());
    thread.stack.set_local(0, Value(thread.stack.local(0).as_int() + thread.stack.local(1).as_int()));
    return 1;
}

static void test_primitive_class_method() {
    VM vm;
    vm.function_prototypes.front().stack_size = 5;
    Value method = vm.make_c_function(native_add_method, 2);
    auto method_root = vm.gc.root(method);
    vm.int_class->set_method(vm.make_string_value("add"), method.as_closure());
    vm.constants = {
        Value((int64_t)40),
        Value((int64_t)2),
        vm.make_string("add"),
    };
    vm.code = {
        iLoadConst(0, 0),     // receiver = 40
        iLoadConst(1, 1),     // argument = 2
        iMove(2, 0),          // method local[0] = receiver / return slot
        iMove(3, 1),          // method local[1] = explicit argument
        iLoadConst(4, 2),     // member name = "add"
        iCallMember(2, 4, 1), // method receives receiver without moving arguments
        iAdjustResults(2, 1),
        iHalt(),
    };

    vm.run();
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(2).as_int() == 42);
}

static void test_dynamic_and_constant_name_lookup() {
    VM vm;
    vm.define_global("answer", Value(static_cast<std::int64_t>(42)));
    vm.string_class->set_field_unchecked(vm.make_string_value("marker"), Value(static_cast<std::int64_t>(5)));
    vm.constants = {
        vm.make_string("answer"),
        vm.make_string("marker"),
        Value::from_class(vm.string_class),
    };
    vm.code = {
        iLoadConst(0, 0),
        iGetGlobal(1, 0),
        iGetGlobalConst(2, 0),
        iLoadConst(3, 2),
        iLoadConst(4, 1),
        iGetMember(5, 3, 4),
        iLoadConst(6, 2),
        iGetMemberConst(6, 1),
        iHalt(),
    };

    vm.run();
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(1).as_int() == 42);
    assert(vm.current_thread()->stack.local(2).as_int() == 42);
    assert(vm.current_thread()->stack.local(5).as_int() == 5);
    assert(vm.current_thread()->stack.local(6).as_int() == 5);
}

static void test_host_call_api() {
    VM vm;
    vm.code = {
        iAdd(2, 0, 1),
        iReturnValue(2),
    };

    const int function_slot = vm.push_closure(0, 2);
    vm.current_thread()->stack.push(Value((int64_t)10));
    vm.current_thread()->stack.push(Value((int64_t)20));
    vm.current_thread()->stack.push(Value((int64_t)99)); // 与本次调用无关，允许留在调用区间之后
    const bool called = vm.call(function_slot, 2);

    assert(called);
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.size() == 2);
    assert(vm.current_thread()->stack.at(function_slot).is_int());
    assert(vm.current_thread()->stack.at(function_slot).as_int() == 30);
    assert(vm.current_thread()->stack.at(function_slot + 1).is_int());
    assert(vm.current_thread()->stack.at(function_slot + 1).as_int() == 99);
}

static void test_host_call_flexible_arity() {
    VM missing_vm;
    missing_vm.code = {iReturnValues(0, 3)};
    const int missing_function = missing_vm.push_closure(0, 3);
    missing_vm.current_thread()->stack.push(Value((int64_t)10));
    missing_vm.current_thread()->stack.push(Value((int64_t)20));
    assert(missing_vm.call(missing_function, 2));
    assert(missing_vm.current_thread()->error.empty());
    assert(missing_vm.current_thread()->argument_count() == 0);
    assert(missing_vm.current_thread()->stack.size() == 3);
    assert(missing_vm.current_thread()->stack.at(0).as_int() == 10);
    assert(missing_vm.current_thread()->stack.at(1).as_int() == 20);
    assert(missing_vm.current_thread()->stack.at(2).is_null());

    VM extra_vm;
    extra_vm.code = {iReturnValues(0, 3)};
    const int extra_function = extra_vm.push_closure(0, 3);
    extra_vm.current_thread()->stack.push(Value((int64_t)10));
    extra_vm.current_thread()->stack.push(Value((int64_t)20));
    extra_vm.current_thread()->stack.push(Value((int64_t)30));
    extra_vm.current_thread()->stack.push(Value((int64_t)40));
    assert(extra_vm.call(extra_function, 4));
    assert(extra_vm.current_thread()->error.empty());
    assert(extra_vm.current_thread()->argument_count() == 0);
    assert(extra_vm.current_thread()->stack.size() == 3);
    assert(extra_vm.current_thread()->stack.at(0).as_int() == 10);
    assert(extra_vm.current_thread()->stack.at(1).as_int() == 20);
    assert(extra_vm.current_thread()->stack.at(2).as_int() == 30);
}

static void test_c_function_call_paths() {
    VM vm;
    Value function = vm.make_c_function(c_increment_pair, 1);
    ClosureObject* closure = function.as_closure();
    assert(function.type == ValueType::CFunction);
    assert(closure->is_c_function());
    assert(closure->c_function == c_increment_pair);

    vm.current_thread()->stack.push(function);
    vm.current_thread()->stack.push(Value((int64_t)41));
    assert(vm.call(0, 1));
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.size() == 2);
    assert(vm.current_thread()->stack.at(0).as_int() == 41);
    assert(vm.current_thread()->stack.at(1).as_int() == 42);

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
    assert(bytecode_vm.current_thread()->error.empty());
    assert(bytecode_vm.current_thread()->stack.local(2).as_int() == 7);
    assert(bytecode_vm.current_thread()->stack.local(3).as_int() == 8);
}

static void test_c_function_actual_argument_count() {
    VM missing_vm;
    missing_vm.current_thread()->stack.push(missing_vm.make_c_function(c_echo_actual_arguments, 3));
    missing_vm.current_thread()->stack.push(Value((int64_t)10));
    missing_vm.current_thread()->stack.push(Value((int64_t)20));
    assert(missing_vm.call(0, 2));
    assert(missing_vm.current_thread()->error.empty());
    assert(missing_vm.current_thread()->argument_count() == 0);
    assert(missing_vm.current_thread()->stack.size() == 4);
    assert(missing_vm.current_thread()->stack.at(0).as_int() == 2);
    assert(missing_vm.current_thread()->stack.at(1).as_int() == 10);
    assert(missing_vm.current_thread()->stack.at(2).as_int() == 20);
    assert(missing_vm.current_thread()->stack.at(3).is_null());

    VM extra_vm;
    extra_vm.current_thread()->stack.push(extra_vm.make_c_function(c_echo_actual_arguments, 3));
    extra_vm.current_thread()->stack.push(Value((int64_t)10));
    extra_vm.current_thread()->stack.push(Value((int64_t)20));
    extra_vm.current_thread()->stack.push(Value((int64_t)30));
    extra_vm.current_thread()->stack.push(Value((int64_t)40));
    assert(extra_vm.call(0, 4));
    assert(extra_vm.current_thread()->error.empty());
    assert(extra_vm.current_thread()->argument_count() == 0);
    assert(extra_vm.current_thread()->stack.size() == 5);
    assert(extra_vm.current_thread()->stack.at(0).as_int() == 4);
    assert(extra_vm.current_thread()->stack.at(1).as_int() == 10);
    assert(extra_vm.current_thread()->stack.at(2).as_int() == 20);
    assert(extra_vm.current_thread()->stack.at(3).as_int() == 30);
    assert(extra_vm.current_thread()->stack.at(4).as_int() == 40);
}

static void test_c_function_captures_survive_collection() {
    VM vm;
    const std::string text(80, 'x');
    const Value captures[] = {vm.make_string(text), Value(static_cast<std::int64_t>(7))};
    vm.gc.set_next_collection(0);

    const Value function = vm.make_c_function(c_echo_actual_arguments, 0, captures, 2);
    vm.current_thread()->stack.push(function);
    vm.gc.collect();

    const ClosureObject* closure = function.as_closure();
    assert(closure->upvalue_count == 2);
    assert(vm.read_upvalue(*closure->upvalues[0]).as_string_view() == text);
    assert(vm.read_upvalue(*closure->upvalues[1]).as_int() == 7);
}

static void test_c_function_frame_survives_bytecode_callback() {
    VM vm;
    vm.code = {iReturnValue(0)};
    vm.current_thread()->stack.push(vm.make_c_function(c_call_bytecode, 2));
    vm.push_closure(0, 1);
    vm.current_thread()->stack.push(Value(std::int64_t{42}));

    assert(vm.call(0, 2));
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->call_stack.empty());
    assert(vm.current_thread()->current_closure() == nullptr);
    assert(vm.current_thread()->argument_count() == 0);
    assert(vm.current_thread()->stack.size() == 1);
    assert(vm.current_thread()->stack.at(0).as_int() == 42);
}

static void test_closure_temporary_root_during_upvalue_allocation() {
    VM vm;
    vm.code = {iHalt()};
    vm.current_thread()->stack.push(Value(static_cast<std::int64_t>(42)));

    FunctionPrototype& prototype = vm.function_prototypes.front();
    vm.function_prototypes.emplace_back();
    assert(&prototype == &vm.function_prototypes.front());
    assert(&vm.code == &prototype.code);
    prototype.entry = 0;
    prototype.upvalues.push_back({true, 0});
    prototype.upvalues.push_back({true, 0});
    prototype.upvalues.push_back({true, 0});

    const std::size_t closure_size = sizeof(ClosureObject) + ClosureObject::extra_size(prototype.upvalues.size());
    vm.gc.set_next_collection(vm.gc.allocated_bytes() + closure_size);
    ClosureObject* closure = vm.instantiate_closure(vm.host_unit, 0);
    assert(closure != nullptr);
    assert(vm.current_thread()->error.empty());
    assert(closure->upvalue_count == 3);
    assert(closure->gc_size == closure_size);
    assert(closure->upvalues[0] == closure->upvalues[1]);
    assert(closure->upvalues[1] == closure->upvalues[2]);

    vm.current_thread()->stack.push(Value::from_function(closure));
    vm.gc.collect();
    assert(vm.current_thread()->stack.at(1).as_closure() == closure);
    assert(closure->upvalues[0]->is_open());
}

static void test_thread_run_returns_values_to_main_thread() {
    VM vm;
    vm.code = {iReturnValues(0, 3)};
    Value function = vm.make_function(static_cast<std::uint64_t>(0), 3);
    vm.gc.set_next_collection(vm.gc.allocated_bytes());
    Thread* thread = vm.create_thread(function);
    auto thread_root = vm.gc.root(thread);
    assert(thread != nullptr);
    assert(vm.main_thread == vm.current_thread());
    assert(thread->closure == function.as_closure());
    assert(thread->state == ThreadState::Ready);

    thread->stack.push(Value(static_cast<std::int64_t>(10)));
    thread->stack.push(Value(static_cast<std::int64_t>(20)));
    thread->stack.push(vm.make_string("thread-owned heap string"));
    vm.main_thread->stack.push(Value(static_cast<std::int64_t>(99)));
    vm.gc.collect();
    int result_count = 0;
    assert(vm.run(thread, result_count));
    assert(vm.current_thread() == vm.main_thread);
    assert(thread->state == ThreadState::Dead);
    assert(thread->closure == nullptr);
    assert(thread->error.empty());
    assert(thread->result_count == 3);
    assert(thread->stack.size() == 0);
    assert(result_count == 3);
    assert(vm.main_thread->stack.at(0).as_int() == 99);
    assert(vm.main_thread->stack.at(1).as_int() == 10);
    assert(vm.main_thread->stack.at(2).as_int() == 20);
    assert(vm.main_thread->stack.at(3).as_string_view() == "thread-owned heap string");

    result_count = 99;
    assert(!vm.run(thread, result_count));
    assert(result_count == 0);

    VM another_vm;
    Thread* foreign_thread = another_vm.create_thread(another_vm.make_function(static_cast<std::uint64_t>(0), 0));
    assert(!vm.run(foreign_thread, result_count));
}

static void test_thread_run_keeps_runtime_error_on_worker() {
    VM vm;
    vm.code = {
        iDiv(0, 0, 1),
        iReturnValue(0),
    };
    Thread* thread = vm.create_thread(vm.make_function(static_cast<std::uint64_t>(0), 2));
    thread->stack.push(Value(static_cast<std::int64_t>(1)));
    thread->stack.push(Value(static_cast<std::int64_t>(0)));

    int result_count = 0;
    assert(!vm.run(thread, result_count));
    assert(result_count == 0);
    assert(thread->state == ThreadState::Dead);
    assert(thread->closure == nullptr);
    assert(thread->error.get()->trace_text() == "division by zero");
    assert(vm.current_thread() == vm.main_thread);
    assert(vm.main_thread->error.empty());
    assert(vm.main_thread->stack.size() == 0);
}

static void test_thread_run_accepts_c_function_entry() {
    VM vm;
    Thread* thread = vm.create_thread(vm.make_c_function(c_increment_pair, 1));
    assert(thread != nullptr);
    thread->stack.push(Value(static_cast<std::int64_t>(41)));

    int result_count = 0;
    assert(vm.run(thread, result_count));
    assert(result_count == 2);
    assert(thread->state == ThreadState::Dead);
    assert(thread->error.empty());
    assert(vm.main_thread->stack.at(0).as_int() == 41);
    assert(vm.main_thread->stack.at(1).as_int() == 42);
}

static void test_open_upvalue_remembers_owning_thread() {
    VM vm;
    vm.function_prototypes.emplace_back();
    FunctionPrototype& prototype = vm.function_prototypes.back();
    prototype.code = {
        iGetUpvalue(0, 0),
        iReturnValue(0),
    };
    prototype.upvalues.push_back({true, 0});
    vm.main_thread->stack.push(Value(static_cast<std::int64_t>(42)));

    ClosureObject* closure = vm.instantiate_closure(vm.host_unit, 1);
    assert(closure != nullptr);
    assert(closure->upvalues[0]->open.thread == vm.main_thread);
    Thread* thread = vm.create_thread(closure);

    int result_count = 0;
    assert(vm.run(thread, result_count));
    assert(result_count == 1);
    assert(vm.main_thread->stack.at(1).as_int() == 42);
    assert(closure->upvalues[0]->is_open());
    vm.close_upvalues(0);
    assert(!closure->upvalues[0]->is_open());
}

static void test_dead_thread_releases_entry_closure() {
    VM vm;
    const std::size_t baseline = vm.gc.object_count();
    CompiledUnitBuilder builder;
    builder.function_prototypes.front().arity = 1;
    builder.function_prototypes.front().code = {iReturnValue(0)};
    CompiledUnit* unit = vm.pack_compiled_unit(builder);
    Value function = vm.make_function(unit, 0);
    Thread* thread = vm.create_thread(function);
    {
        auto thread_root = vm.gc.root(thread);
        thread->stack.push(Value(static_cast<std::int64_t>(7)));

        int result_count = 0;
        assert(vm.run(thread, result_count));
        assert(result_count == 1);
        assert(thread->closure == nullptr);
    }
    vm.main_thread->stack.truncate(0);
    vm.gc.collect();
    assert(vm.gc.object_count() == baseline);
}

static void test_thread_object_is_owned_by_reachable_value() {
    VM vm;
    vm.code = {iReturnValues(0, 0)};
    const std::size_t baseline = vm.gc.object_count();
    Value function = vm.make_function(static_cast<std::uint64_t>(0));
    Thread* thread = vm.create_thread(function);
    vm.main_thread->stack.push(Value::from_instance(thread));

    vm.gc.collect();
    assert(vm.gc.object_count() == baseline + 2); // closure and Thread
    assert(dynamic_cast<Thread*>(vm.main_thread->stack.at(0).as_instance()) == thread);

    vm.main_thread->stack.truncate(0);
    vm.gc.collect();
    assert(vm.gc.object_count() == baseline);
}

static void test_unreachable_suspended_thread_cycle_is_collected() {
    VM vm;
    vm.gc.collect();
    const std::size_t baseline = vm.gc.object_count();
    const int chunk = vm.loadstring("var value = 42; var read = fun() { return value }; yield read");
    Thread* worker = vm.create_thread(vm.current_thread()->stack.at(chunk));
    vm.current_thread()->stack.truncate(0);
    {
        auto worker_root = vm.gc.root(worker);
        int result_count = 0;
        assert(vm.run(worker, result_count));
        assert(result_count == 1);
        assert(worker->state == ThreadState::Suspended);
        assert(!worker->open_upvalues.empty());
    }
    vm.main_thread->stack.truncate(0);
    vm.gc.collect();
    assert(vm.gc.object_count() == baseline);
}

int main() {
    test_gc_threshold_and_global();
    test_gc_large_allocation_threshold();
    test_linked_temporary_roots();
    test_slot_buffer_storage();
    test_stack_storage();
    test_instruction_layout();
    test_call_add();
    test_call_multi_ret();
    test_conditional_jumps_evaluate_truthiness();
    test_int64_arithmetic_and_comparison_precision();
    test_call_function_value();
    test_primitive_class_method();
    test_dynamic_and_constant_name_lookup();
    test_host_call_api();
    test_host_call_flexible_arity();
    test_c_function_call_paths();
    test_c_function_actual_argument_count();
    test_c_function_captures_survive_collection();
    test_c_function_frame_survives_bytecode_callback();
    test_closure_temporary_root_during_upvalue_allocation();
    test_thread_run_returns_values_to_main_thread();
    test_thread_run_keeps_runtime_error_on_worker();
    test_thread_run_accepts_c_function_entry();
    test_open_upvalue_remembers_owning_thread();
    test_dead_thread_releases_entry_closure();
    test_thread_object_is_owned_by_reachable_value();
    test_unreachable_suspended_thread_cycle_is_collected();
    return 0;
}
