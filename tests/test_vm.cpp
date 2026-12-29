#include "alang/vm.h"
#include "alang/slot_buffer_object.h"

#include <algorithm>
#include <array>
#include <cassert>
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

static void test_weak_field_modes() {
    VM vm;
    PlainObject* fields = vm.allocate<PlainObject>();
    auto fields_root = vm.gc.root(fields);

    fields->set_weak_mode(true, false);
    PlainObject* key = vm.allocate<PlainObject>();
    PlainObject* value = vm.allocate<PlainObject>();
    {
        auto key_root = vm.gc.root(key);
        fields->set_field(Value::from_plain_object(key), Value::from_plain_object(value));
        vm.gc.collect();
        assert(vm.gc.owns(key) && vm.gc.owns(value));
        assert(fields->fields.size() == 1);
    }
    vm.gc.collect();
    assert(!vm.gc.owns(key) && !vm.gc.owns(value));
    assert(fields->fields.empty());

    // An immediate key stays alive, and so does its value under weak-key mode.
    PlainObject* immediate_value = vm.allocate<PlainObject>();
    fields->set_field(Value(7), Value::from_plain_object(immediate_value));
    vm.gc.collect();
    assert(vm.gc.owns(immediate_value));
    assert(fields->find_field(Value(7)) != nullptr);

    fields->set_weak_mode(false, true);
    vm.gc.collect();
    assert(!vm.gc.owns(immediate_value));
    assert(fields->find_field(Value(7)) == nullptr);

    key = vm.allocate<PlainObject>();
    value = vm.allocate<PlainObject>();
    fields->set_field(Value::from_plain_object(key), Value::from_plain_object(value));
    vm.gc.collect();
    assert(vm.gc.owns(key));
    assert(!vm.gc.owns(value));
    assert(fields->fields.empty());
    vm.gc.collect();
    assert(!vm.gc.owns(key));

    fields->set_weak_mode(true, true);
    key = vm.allocate<PlainObject>();
    value = vm.allocate<PlainObject>();
    {
        auto key_root = vm.gc.root(key);
        fields->set_field(Value::from_plain_object(key), Value::from_plain_object(value));
        vm.gc.collect();
        assert(vm.gc.owns(key));
        assert(!vm.gc.owns(value));
        assert(fields->fields.empty());
    }

    // Changing the mode of an existing table updates its current bucket.
    key = vm.allocate<PlainObject>();
    fields->set_weak_mode(false, false);
    fields->set_field(Value::from_plain_object(key), Value(19));
    vm.gc.collect();
    assert(vm.gc.owns(key));
    fields->set_weak_mode(true, false);
    vm.gc.collect();
    assert(!vm.gc.owns(key));
    assert(fields->fields.empty());
}

static void test_weak_fields_keep_strings() {
    VM vm;
    PlainObject* fields = vm.allocate<PlainObject>();
    auto fields_root = vm.gc.root(fields);

    // A heap string key is strong even when keys are weak, and keeps its value alive.
    fields->set_weak_mode(true, false);
    PlainObject* object_value = vm.allocate<PlainObject>();
    StringObject* string_key_object;
    {
        auto value_root = vm.gc.root(object_value);
        const Value string_key = vm.make_string("a heap string key for weak fields");
        string_key_object = string_key.as_string();
        fields->set_field(string_key, Value::from_plain_object(object_value));
    }
    vm.gc.collect();
    assert(vm.gc.owns(string_key_object) && vm.gc.owns(object_value));
    assert(fields->find_field("a heap string key for weak fields") != nullptr);

    // A heap string value is strong even when values are weak.
    fields->set_weak_mode(false, true);
    const Value string_value = vm.make_string("a heap string value for weak fields");
    StringObject* string_value_object = string_value.as_string();
    fields->set_field(Value(7), string_value);
    vm.gc.collect();
    assert(vm.gc.owns(string_value_object));
    assert(fields->find_field(Value(7))->as_string_view() == string_value.as_string_view());

    // Both strings survive when both sides are weak; an object value still does not.
    fields->set_weak_mode(true, true);
    const Value both_key = vm.make_string("another heap string key for weak fields");
    auto key_root = vm.gc.root(both_key);
    const Value both_value = vm.make_string("another heap string value for weak fields");
    StringObject* both_key_object = both_key.as_string();
    StringObject* both_value_object = both_value.as_string();
    fields->set_field(both_key, both_value);
    PlainObject* weak_object_value = vm.allocate<PlainObject>();
    fields->set_field(Value(8), Value::from_plain_object(weak_object_value));
    vm.gc.collect();
    assert(vm.gc.owns(both_key_object) && vm.gc.owns(both_value_object));
    assert(fields->find_field("another heap string key for weak fields") != nullptr);
    assert(!vm.gc.owns(weak_object_value));
    assert(fields->find_field(Value(8)) == nullptr);
}

static void test_weak_key_ephemerons() {
    VM vm;
    PlainObject* fields = vm.allocate<PlainObject>();
    auto fields_root = vm.gc.root(fields);
    fields->set_weak_mode(true, false);

    PlainObject* key = vm.allocate<PlainObject>();
    PlainObject* value = vm.allocate<PlainObject>();
    {
        auto key_root = vm.gc.root(key);
        auto value_root = vm.gc.root(value);
        value->set_field("back", Value::from_plain_object(key));
        fields->set_field(Value::from_plain_object(key), Value::from_plain_object(value));
    }
    // The value's reference back to the key must not keep this entry alive.
    vm.gc.collect();
    assert(!vm.gc.owns(key) && !vm.gc.owns(value));
    assert(fields->fields.empty());

    PlainObject* first_key = vm.allocate<PlainObject>();
    PlainObject* next_key = vm.allocate<PlainObject>();
    PlainObject* first_value = vm.allocate<PlainObject>();
    PlainObject* next_value = vm.allocate<PlainObject>();
    {
        const std::array<Object*, 4> objects{first_key, next_key, first_value, next_value};
        auto roots = vm.gc.root(objects.data(), objects.size());
        first_value->set_field("next", Value::from_plain_object(next_key));
        fields->set_field(Value::from_plain_object(first_key), Value::from_plain_object(first_value));
        fields->set_field(Value::from_plain_object(next_key), Value::from_plain_object(next_value));
    }
    {
        auto first_key_root = vm.gc.root(first_key);
        vm.gc.collect();
        assert(vm.gc.owns(first_value) && vm.gc.owns(next_key) && vm.gc.owns(next_value));
        assert(fields->fields.size() == 2);
    }
    vm.gc.collect();
    assert(!vm.gc.owns(first_key) && !vm.gc.owns(next_key));
    assert(!vm.gc.owns(first_value) && !vm.gc.owns(next_value));
    assert(fields->fields.empty());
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

static Value make_test_function(VM& vm, CompiledUnitBuilder& builder) {
    CompiledUnit* unit = vm.pack_compiled_unit(builder);
    auto unit_root = vm.gc.root(unit);
    return vm.make_function(unit, 0);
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
    const Instruction member_const = iCallMemberConst(1, 2, 3);
    assert(GET_OP(member_const) == Op::CallMember && GET_K(member_const));
    assert(GET_A(member_const) == 1 && GET_B(member_const) == 2 && GET_C(member_const) == 3);
    const Instruction member_vararg_const = iCallMemberVarargConst(4, 5, 6);
    assert(GET_OP(member_vararg_const) == Op::CallMemberVararg && GET_K(member_vararg_const));
    assert(GET_A(member_vararg_const) == 4 && GET_B(member_vararg_const) == 5 && GET_C(member_vararg_const) == 6);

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

static Value run_integer_fast_unit(const std::vector<Instruction>& code, const std::vector<Value>& constants,
    const Value& first, const Value& second = Value::null()) {
    VM vm;
    CompiledUnitBuilder builder;
    FunctionPrototype& prototype = builder.function_prototypes.front();
    prototype.arity = 2;
    prototype.stack_size = 3;
    prototype.code = code;
    prototype.constants = constants;
    vm.current_thread()->stack.push(make_test_function(vm, builder));
    vm.current_thread()->stack.push(first);
    vm.current_thread()->stack.push(second);
    assert(vm.call(0, 2));
    assert(vm.current_thread()->stack.size() == 1);
    return vm.current_thread()->stack.at(0);
}

static void test_integer_fast_instructions() {
    const Value five(std::int64_t{5});
    assert(run_integer_fast_unit({iAddI(2, 0, 2), iReturnValue(2)}, {}, five).as_int() == 7);
    assert(run_integer_fast_unit({iAddI(2, 0, 2), iReturnValue(2)}, {}, Value(1.5)).as_float() == 3.5);
    assert(run_integer_fast_unit({iModI(2, 0, 2), iReturnValue(2)}, {}, Value(std::int64_t{-5})).as_int() == 1);
    assert(run_integer_fast_unit({iModI(2, 0, 2), iReturnValue(2)}, {}, Value(-5.5)).as_float() == 0.5);
    assert(run_integer_fast_unit({iAddInt(2, 0, 1), iReturnValue(2)}, {}, five, Value(std::int64_t{3})).as_int() == 8);
    assert(run_integer_fast_unit({iAddInt(2, 0, 1), iReturnValue(2)}, {}, Value(1.5), five).as_float() == 6.5);
    assert(run_integer_fast_unit({iSubInt(2, 0, 1), iReturnValue(2)}, {}, five, Value(std::int64_t{3})).as_int() == 2);
    assert(run_integer_fast_unit({iSubInt(2, 0, 1), iReturnValue(2)}, {}, Value(1.5), five).as_float() == -3.5);

    const std::vector<Instruction> equal_code = {
        iTestEqInt(0, 2),
        iJump(4),
        iLoadInt(2, 1),
        iReturnValue(2),
        iLoadInt(2, 0),
        iReturnValue(2),
    };
    assert(run_integer_fast_unit(equal_code, {}, Value(std::int64_t{2})).as_int() == 1);
    assert(run_integer_fast_unit(equal_code, {}, Value(2.0)).as_int() == 1);
    assert(run_integer_fast_unit(equal_code, {}, Value(std::int64_t{3})).as_int() == 0);

    const std::vector<Instruction> less_code = {
        iTestLtIntK(0, 0),
        iJump(4),
        iLoadInt(2, 1),
        iReturnValue(2),
        iLoadInt(2, 0),
        iReturnValue(2),
    };
    const std::vector<Value> bound = {Value(std::int64_t{3})};
    assert(run_integer_fast_unit(less_code, bound, Value(std::int64_t{2})).as_int() == 1);
    assert(run_integer_fast_unit(less_code, bound, Value(3.5)).as_int() == 0);
    const std::vector<Value> large_bound = {Value(std::int64_t{9007199254740993LL})};
    assert(run_integer_fast_unit(less_code, large_bound, Value(std::int64_t{9007199254740992LL})).as_int() == 1);

    VM vm;
    CompiledUnitBuilder builder;
    FunctionPrototype& prototype = builder.function_prototypes.front();
    prototype.stack_size = 2;
    prototype.code = {iLoadInt(0, 7), iModI(1, 0, 0), iReturnValue(1)};
    vm.current_thread()->stack.push(make_test_function(vm, builder));
    assert(!vm.call(0));
    assert(!vm.current_thread()->error.empty());
}

static void test_host_call_api() {
    VM vm;
    CompiledUnitBuilder builder;
    FunctionPrototype& prototype = builder.function_prototypes.front();
    prototype.arity = 2;
    prototype.stack_size = 3;
    prototype.code = {
        iAdd(2, 0, 1),
        iReturnValue(2),
    };

    const int function_slot = vm.current_thread()->stack.size();
    vm.current_thread()->stack.push(make_test_function(vm, builder));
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
    CompiledUnitBuilder builder;
    builder.function_prototypes.front().arity = 3;
    builder.function_prototypes.front().stack_size = 3;
    builder.function_prototypes.front().code = {iReturnValues(0, 3)};
    const int missing_function = missing_vm.current_thread()->stack.size();
    missing_vm.current_thread()->stack.push(make_test_function(missing_vm, builder));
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
    const int extra_function = extra_vm.current_thread()->stack.size();
    extra_vm.current_thread()->stack.push(make_test_function(extra_vm, builder));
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
    CompiledUnitBuilder builder;
    builder.function_prototypes.front().arity = 1;
    builder.function_prototypes.front().stack_size = 1;
    builder.function_prototypes.front().code = {iReturnValue(0)};
    vm.current_thread()->stack.push(vm.make_c_function(c_call_bytecode, 2));
    vm.current_thread()->stack.push(make_test_function(vm, builder));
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
    vm.current_thread()->stack.push(Value(static_cast<std::int64_t>(42)));

    CompiledUnitBuilder builder;
    FunctionPrototype& prototype = builder.function_prototypes.front();
    prototype.entry = 0;
    prototype.code = {iReturnValues(0, 0)};
    prototype.upvalues.push_back({true, 0});
    prototype.upvalues.push_back({true, 0});
    prototype.upvalues.push_back({true, 0});

    const std::size_t closure_size = sizeof(ClosureObject) + ClosureObject::extra_size(prototype.upvalues.size());
    CompiledUnit* unit = vm.pack_compiled_unit(builder);
    auto unit_root = vm.gc.root(unit);
    vm.gc.set_next_collection(vm.gc.allocated_bytes() + closure_size);
    ClosureObject* closure = vm.instantiate_closure(unit, 0);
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

static void test_open_upvalues_out_of_capture_order() {
    VM vm;
    Thread* thread = vm.main_thread;
    constexpr int count = 12;
    for (int index = 0; index < count; ++index) {
        thread->stack.push(Value(static_cast<std::int64_t>(100 + index)));
    }

    UpvalueObject* captured[count]{};
    constexpr int capture_order[count] = {9, 2, 11, 0, 5, 7, 1, 8, 6, 10, 3, 4};
    for (int index : capture_order) {
        captured[index] = vm.capture_upvalue(static_cast<std::size_t>(index));
    }
    assert(thread->open_upvalues.size() == count);
    for (int index = 0; index < count; ++index) {
        assert(thread->open_upvalues[index].stack_index == static_cast<std::size_t>(index));
        assert(thread->open_upvalues[index].upvalue == captured[index]);
        assert(vm.capture_upvalue(static_cast<std::size_t>(index)) == captured[index]);
    }

    vm.gc.collect();
    for (int index = 0; index < count; ++index) {
        assert(vm.gc.owns(captured[index]));
    }
    vm.close_upvalues(6);
    assert(thread->open_upvalues.size() == 6);
    for (int index = 0; index < count; ++index) {
        assert(captured[index]->is_open() == (index < 6));
        assert(vm.read_upvalue(*captured[index]).as_int() == 100 + index);
    }

    vm.close_upvalues(0);
    assert(thread->open_upvalues.empty());
    for (UpvalueObject* upvalue : captured) {
        assert(!upvalue->is_open());
    }
    UpvalueObject* reused = vm.capture_upvalue(4);
    assert(reused != captured[4]);
    assert(vm.read_upvalue(*reused).as_int() == 104);
    vm.close_upvalues(0);
}

static void test_thread_run_returns_values_to_main_thread() {
    VM vm;
    CompiledUnitBuilder builder;
    builder.function_prototypes.front().arity = 3;
    builder.function_prototypes.front().stack_size = 3;
    builder.function_prototypes.front().code = {iReturnValues(0, 3)};
    Value function = make_test_function(vm, builder);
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
    Thread* foreign_thread = another_vm.create_thread(another_vm.make_c_function(c_increment_pair, 1));
    assert(!vm.run(foreign_thread, result_count));
}

static void test_thread_run_keeps_runtime_error_on_worker() {
    VM vm;
    CompiledUnitBuilder builder;
    builder.function_prototypes.front().arity = 2;
    builder.function_prototypes.front().stack_size = 2;
    builder.function_prototypes.front().code = {
        iDiv(0, 0, 1),
        iReturnValue(0),
    };
    Thread* thread = vm.create_thread(make_test_function(vm, builder));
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
    CompiledUnitBuilder builder;
    builder.function_prototypes.emplace_back();
    FunctionPrototype& prototype = builder.function_prototypes.back();
    prototype.code = {
        iGetUpvalue(0, 0),
        iReturnValue(0),
    };
    prototype.upvalues.push_back({true, 0});
    vm.main_thread->stack.push(Value(static_cast<std::int64_t>(42)));

    CompiledUnit* unit = vm.pack_compiled_unit(builder);
    auto unit_root = vm.gc.root(unit);
    ClosureObject* closure = vm.instantiate_closure(unit, 1);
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
    const std::size_t baseline = vm.gc.object_count();
    Thread* thread = vm.create_thread(vm.make_c_function(c_increment_pair, 1));
    vm.main_thread->stack.push(Value::from_instance(thread));

    vm.gc.collect();
    assert(vm.gc.object_count() == baseline + 3); // CFunction closure, Thread and its field buckets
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
    test_weak_field_modes();
    test_weak_fields_keep_strings();
    test_weak_key_ephemerons();
    test_slot_buffer_storage();
    test_stack_storage();
    test_instruction_layout();
    test_int64_arithmetic_and_comparison_precision();
    test_integer_fast_instructions();
    test_host_call_api();
    test_host_call_flexible_arity();
    test_c_function_call_paths();
    test_c_function_actual_argument_count();
    test_c_function_captures_survive_collection();
    test_c_function_frame_survives_bytecode_callback();
    test_closure_temporary_root_during_upvalue_allocation();
    test_open_upvalues_out_of_capture_order();
    test_thread_run_returns_values_to_main_thread();
    test_thread_run_keeps_runtime_error_on_worker();
    test_thread_run_accepts_c_function_entry();
    test_open_upvalue_remembers_owning_thread();
    test_dead_thread_releases_entry_closure();
    test_thread_object_is_owned_by_reachable_value();
    test_unreachable_suspended_thread_cycle_is_collected();
    return 0;
}
