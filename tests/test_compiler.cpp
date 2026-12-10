#include "array.h"
#include "compiler.h"
#include "stdout_capture.h"

#include <cassert>
#include <string>
#include <vector>

using namespace alang;
using alang::test::StdoutCapture;

static int native_method_echo(VM& vm) {
    assert(vm.stack.local(0).is_instance());
    assert(vm.stack.local(1).is_string());
    vm.stack.set_local(0, vm.stack.local(1));
    return 1;
}

static void test_compile_and_run_program() {
    StatementList program = Parser("var total = 1 + 2 * 3; "
                                   "total = total * 2 + 1; "
                                   "print(total); "
                                   "print('hello' .. ' world'); "
                                   "print(null); "
                                   "print(1.5); "
                                   "print(false and ( 1 / 0 ) ); "
                                   "print(~1 & 7); "
                                   "print(7 // 2); "
                                   "print(7 % 2); "
                                   "print(!null); "
                                   "print(1 < 2 and 3 != 4); "
                                   "return total")
                                .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int total_slot = compiler.compile(program);
    assert(vm.call(total_slot));

    assert(vm.error.empty());
    assert(vm.stack.local(total_slot).is_int());
    assert(vm.stack.local(total_slot).as_int() == 15);

    const std::vector<std::string> expected = {
        "15",
        "hello world",
        "null",
        "1.5",
        "false",
        "6",
        "3",
        "1",
        "true",
        "true",
    };
    assert(output.lines() == expected);
}

static void test_boolean_operations() {
    auto program = Parser("print(true and true); "
                          "print(true and false); "
                          "print(false and true); "
                          "print(false and false); "
                          "print(true or true); "
                          "print(true or false); "
                          "print(false or true); "
                          "print(false or false); "
                          "print(!true); "
                          "print(!false); "
                          "print(!null); "
                          "print(!''); "
                          "print(!'text'); "
                          "print(false and ( 1 / 0 ) ); "
                          "print(true or ( 1 / 0 ) ); "
                          "print('' and ( 1 / 0 ) ); "
                          "print('text' or ( 1 / 0 ) ); "
                          "print('' or true); "
                          "print('text' and false); "
                          "print(1 < 2); "
                          "print(1 >= 2); "
                          "print(1 == 1); "
                          "print(1 != 1)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "true",  // true and true
        "false", // true and false
        "false", // false and true
        "false", // false and false
        "true",  // true or true
        "true",  // true or false
        "true",  // false or true
        "false", // false or false
        "false", // !true
        "true",  // !false
        "true",  // !null
        "true",  // !''
        "false", // !'text'
        "false", // false and (1 / 0)
        "true",  // true or (1 / 0)
        "false", // '' and (1 / 0)
        "true",  // 'text' or (1 / 0)
        "true",  // '' or true
        "false", // 'text' and false
        "true",  // 1 < 2
        "false", // 1 >= 2
        "true",  // 1 == 1
        "false", // 1 != 1
    };
    assert(output.lines() == expected);
}

static void assert_bool_runtime_error(const std::string& source) {
    auto program = Parser(source).parse_program();
    VM vm;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    const bool called = vm.call(chunk_slot);
    assert(!called);

    assert(vm.error.find("number cannot be converted to bool") != std::string::npos);
}

static void test_number_cannot_convert_to_bool() {
    assert_bool_runtime_error("print(!0)");
    assert_bool_runtime_error("print(!1.5)");
    assert_bool_runtime_error("print(1 and true)");
    assert_bool_runtime_error("print(false or 1)");
}

static void test_object_boolean_conversion() {
    VM vm;
    const char* error = nullptr;

    Value empty_bytes = Value::from_bytes(vm.allocate<BytesObject>());
    Value empty_result = bool_eval(empty_bytes, error);
    assert(error == nullptr);
    assert(empty_result.is_bool() && !empty_result.as_bool());

    Value bytes = Value::from_bytes(vm.allocate<BytesObject>(std::vector<std::uint8_t>{1, 2, 3}));
    Value bytes_result = bool_eval(bytes, error);
    assert(error == nullptr);
    assert(bytes_result.is_bool() && bytes_result.as_bool());

    Value object = Value::from_class(vm.allocate<ClassObject>("Example"));
    Value object_result = bool_eval(object, error);
    assert(error == nullptr);
    assert(object_result.is_bool() && object_result.as_bool());
}

static void test_if_statement() {
    auto program = Parser(R"(
var result = 0
if ( false ) {
    result = 1
    print(1 / 0)
}
elseif ( 'text' ) {
    result = 2
}
elseif ( ( 1 / 0 ) > 0 ) {
    result = 3
}
else {
    result = 4
}
print(result)
if ( '' ) {
    print(1 / 0)
}
else {
    print('else')
}
if ( true ) {
    if ( false ) {
        print(1 / 0)
    }
    else {
        print('nested')
    }
}
if ( false ) {
    print(1 / 0)
}
return result
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int result_slot = compiler.compile(program);
    assert(vm.call(result_slot));

    assert(vm.error.empty());
    assert(vm.stack.local(result_slot).is_int());
    assert(vm.stack.local(result_slot).as_int() == 2);
    const std::vector<std::string> expected = {
        "2",
        "else",
        "nested",
    };
    assert(output.lines() == expected);
}

static void test_while_break_and_continue() {
    auto program = Parser(R"(
var i = 0
var sum = 0
while ( i < 6 ) {
    i = i + 1
    if ( i == 2 ) {
        continue
    }
    if ( i == 5 ) {
        break
    }
    sum = sum + i
}
print(i)
print(sum)
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "5",
        "8",
    };
    assert(output.lines() == expected);
}

static void test_nested_while() {
    auto program = Parser(R"(
var outer = 0
var inner = 0
var count = 0
while ( outer < 3 ) {
    outer = outer + 1
    inner = 0
    while ( inner < 4 ) {
        inner = inner + 1
        if ( inner == 2 ) {
            continue
        }
        if ( inner == 3 ) {
            break
        }
        count = count + 1
    }
    if ( outer == 2 ) {
        continue
    }
    count = count + 10
}
print(outer)
print(count)
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "3",
        "23",
    };
    assert(output.lines() == expected);
}

static void test_function_definition_and_call() {
    auto program = Parser(R"(
fun add(left, right) {
    return left + right
}
fun four(value) {
    return add(add(value, value) , add(value, value) )
}
fun apply(operation, left, right) {
    return operation(left, right)
}
var alias = add
print(add)
print(add(20, 22))
print(alias(3, 4))
print(four(5))
print(apply(add, 8, 9))
print(add == alias)
return add
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int add_slot = compiler.compile(program);
    assert(vm.call(add_slot));

    assert(vm.error.empty());
    assert(vm.stack.local(add_slot).is_function());
    const std::uint64_t add_entry = vm.stack.local(add_slot).as_function();
    assert(add_entry < vm.code.size());
    const std::vector<std::string> expected = {
        "function@" + std::to_string(add_entry),
        "42",
        "7",
        "20",
        "17",
        "true",
    };
    assert(output.lines() == expected);
}

static void test_flexible_function_arguments() {
    auto program = Parser(R"(
fun take3(first, second, third) {
    return first, second, third
}

var a, b, c = take3(1, 2)
print(a)
print(b)
print(c)

var d, e, f = take3(3, 4, 5, 6)
print(d)
print(e)
print(f)

class Picker {
    fun pick(self, first, second) {
        return self.label, first, second
    }
}
var picker = new Picker
picker.label = 'tag'
var g, h, i = picker.pick(7)
print(g)
print(h)
print(i)
var j, k, l = picker.pick(8, 9, 10)
print(j)
print(k)
print(l)

print()
print('first', 'ignored')
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "1",
        "2",
        "null",
        "3",
        "4",
        "5",
        "tag",
        "7",
        "null",
        "tag",
        "8",
        "9",
        "null",
        "first",
    };
    assert(output.lines() == expected);
}

static void test_variadic_functions_and_forwarding() {
    auto program = Parser(R"(
fun values(...) {
    return ...
}

var a, b, c = values(1, 2)
print(a)
print(b)
print(c)

fun assign_varargs(...) {
    var first = null
    var second = null
    first, second = ...
    return first, second
}
var assigned_a, assigned_b = assign_varargs(3, 4, 5)
print(assigned_a)
print(assigned_b)

fun ordinary(first, second, third) {
    return first, second, third
}
fun forward_to_ordinary(...) {
    var first, second, third = ordinary(...)
    return first, second, third
}

var d, e, f = forward_to_ordinary(6, 7)
print(d)
print(e)
print(f)
var g, h, i = forward_to_ordinary(8, 9, 10, 11)
print(g)
print(h)
print(i)

var anonymous = fun(...) {
    return ...
}
var j, k = anonymous(12, 13)
print(j)
print(k)
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "1", "2", "null", // declaration captures ... and pads the missing value
        "3", "4",         // assignment captures ... and ignores the extra value
        "6", "7", "null", // forwarding to an ordinary function pads missing arguments
        "8", "9", "10",   // forwarding to an ordinary function hides extra arguments
        "12", "13",       // anonymous variadic functions share the same ABI
    };
    assert(output.lines() == expected);
}

static void test_variadic_c_functions_and_methods() {
    auto program = Parser(R"(
fun create_array(...) {
    return array.create('prefix', ...)
}
var direct = create_array(1, 2, 3)
print(direct.size())
print(direct.get(0))
print(direct.get(3))

class Collector {
    fun collect(...) {
        return array.create(...)
    }
    fun relay(...) {
        var self, first, second = ...
        return self.collect(first, second)
    }
}
var collector = new Collector
var method_values = collector.collect(4, 5, 6)
print(method_values.size())
print(method_values.get(0))
print(method_values.get(3))
var relayed = collector.relay(7, 8)
print(relayed.size())
print(relayed.get(0))
print(relayed.get(1))

fun preserve_outer(...) {
    var first, second = ...
    var nested = collector.collect('nested')
    var after = array.create(...)
    return first, second, after
}
var before_first, before_second, after = preserve_outer(9, 10)
print(before_first)
print(before_second)
print(after.size())
print(after.get(0))
print(after.get(1))

fun forward_to_sub(...) {
    return 'abcd'.sub(...)
}
print(forward_to_sub(1, 3))
)")
                       .parse_program();

    VM vm;
    register_array(vm);
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "4", "prefix", "3",              // array.create CFunction receives prefix plus every expanded value
        "4", "object of Collector", "6", // ... starts with the method receiver
        "3", "object of Collector", "7", // explicit forwarding adds one receiver exactly once
        "9", "10",                       // a nested call does not replace the caller's ...
        "2", "9", "10",
        "bcd", // native MethodDefinition calls also accept expanded ...
    };
    assert(output.lines() == expected);
}

static void test_recursive_function() {
    auto program = Parser(R"(
fun factorial(n) {
    if ( n <= 1 ) {
        return 1
    }
    return n * factorial(n - 1)
}
print(factorial(5))
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "120",
    };
    assert(output.lines() == expected);
}

static void test_function_implicit_return_and_call_statement() {
    auto program = Parser(R"(
fun announce(value) {
    print(value)
}
announce('called')
print(announce('returned'))
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "called",
        "returned",
        "null",
    };
    assert(output.lines() == expected);
}

static void test_anonymous_functions() {
    auto program = Parser(R"(
var add = fun(left, right) {
    return left + right
}

var makeAdder = fun(base) {
    return fun(value) {
        return base + value
    }
}

var factorial = fun(n) {
    if ( n <= 1 ) {
        return 1
    }
    return n * factorial(n - 1)
}

fun apply(operation, value) {
    return operation(value)
}

print(add(20, 22))
var addTen = makeAdder(10)
print(addTen(5))
print(factorial(5))
print(apply(fun(value) { return value + 1 }, 8))
print(fun(value) { return value * 2 }(21))
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "42",
        "15",
        "120",
        "9",
        "42",
    };
    assert(output.lines() == expected);
}

static void test_multiple_assignment_and_returns() {
    auto program = Parser(R"(
fun pair() {
    return 10, 20
}

fun noValues() {
    return
}

var effects = 0
fun mark(value) {
    effects = effects + 1
    return value
}

fun makeSwap() {
    var left = 'left'
    var right = 'right'
    fun swap() {
        left, right = right, left
        return left, right
    }
    return swap
}

class ResultPair {
    fun values() {
        return 30, 40
    }
}

var a = 1
var b = 2
var c = 3
a, b = b, a
print(a)
print(b)

a, b = pair()
print(a)
print(b)

a = pair()
print(a)

a, b, c = pair()
print(a)
print(b)
print(c)

a, b = 1, 2, 3
print(a)
print(b)

a, b, c = 7
print(a)
print(b)
print(c)

a, b, c = 1, pair()
print(a)
print(b)
print(c)

a, b = pair(), mark(99)
print(a)
print(b)

a = 42, mark(100)
print(a)
print(effects)

a, b = noValues()
print(a)
print(b)

var swap = makeSwap()
a, b = swap()
print(a)
print(b)

var resultPair = new ResultPair
a, b = resultPair.values()
print(a)
print(b)
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "2", "1",                             // overlap-safe swap
        "10", "20",                           // expanded final call
        "10",                                 // extra return ignored
        "10", "20", "null", "1", "2",         // extra expression ignored
        "7", "null", "null", "1", "10", "20", // final call fills remainder
        "10", "99",                           // non-final call is one value
        "42", "2",                            // discarded RHS still executes
        "null", "null",                       // zero returns are padded
        "right", "left",                      // upvalue swap
        "30", "40",                           // method multi-return
    };
    assert(output.lines() == expected);
}

static void test_multiple_variable_declaration() {
    auto program = Parser(R"(
fun pair() {
    return 10, 20
}

var effects = 0
fun mark(value) {
    effects = effects + 1
    return value
}

var a, b = pair()
print(a)
print(b)

var c, d, e = pair()
print(c)
print(d)
print(e)

var f, g = 1, 2, mark(99)
print(f)
print(g)
print(effects)

var h, i = i, h
print(h)
print(i)
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "10", "20",         // matching declaration and expanded call
        "10", "20", "null", // missing value is padded
        "1", "2", "1",      // extra value is ignored after its side effect
        "null", "null",     // all declared names start as null before RHS evaluation
    };
    assert(output.lines() == expected);
}

static void test_lua_style_closures_and_multilevel_upvalues() {
    auto program = Parser(R"(
fun callWhileOpen(start) {
    var value = start
    fun add(step) {
        value = value + step
        return value
    }
    var first = add(2)
    return first + add(3)
}

fun makeCounter(start) {
    var value = start
    fun counter(step) {
        value = value + step
        return value
    }
    return counter
}

fun makeShared(start) {
    var value = start
    fun increment( ) {
        value = value + 1
        return value
    }
    fun read( ) {
        return value
    }
    fun run( ) {
        increment( )
        return read( )
    }
    return run
}

fun level1(a) {
    fun level2(b) {
        fun level3(c) {
            fun level4( ) {
                a = a + b + c
                return a
            }
            return level4
        }
        return level3
    }
    return level2
}

fun keepFirstParameter(value) {
    fun get( ) {
        return value
    }
    return get
}

print(callWhileOpen(10))
var firstCounter = makeCounter(10)
var secondCounter = makeCounter(100)
print(firstCounter(2))
print(firstCounter(3))
print(secondCounter(1))
var shared = makeShared(20)
print(shared( ))
print(shared( ))
var l2 = level1(1)
var l3 = l2(2)
var l4 = l3(3)
print(l4( ))
print(l4( ))
var get = keepFirstParameter(42)
print(get( ))
return firstCounter, secondCounter, shared, l4, get
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int first_counter_slot = compiler.compile(program);
    assert(vm.call(first_counter_slot));
    const int second_counter_slot = first_counter_slot + 1;
    const int shared_slot = first_counter_slot + 2;
    const int l4_slot = first_counter_slot + 3;
    const int get_slot = first_counter_slot + 4;

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "27", // inner closure called while its parent frame is open
        "12", "15", "101",
        "21", // two different closures share makeShared.value
        "22",
        "6", // four lexical levels: a + b + c
        "11",
        "42", // local[0] is closed before the return value overwrites it
    };
    assert(output.lines() == expected);

    ClosureObject* first_counter = vm.stack.at(first_counter_slot).as_closure();
    ClosureObject* second_counter = vm.stack.at(second_counter_slot).as_closure();
    assert(first_counter->upvalues.size() == 1);
    assert(second_counter->upvalues.size() == 1);
    assert(!first_counter->upvalues[0]->is_open());
    assert(!second_counter->upvalues[0]->is_open());
    assert(first_counter->upvalues[0] != second_counter->upvalues[0]);

    ClosureObject* shared = vm.stack.at(shared_slot).as_closure();
    assert(shared->upvalues.size() == 2);
    ClosureObject* increment = shared->upvalues[0]->closed.as_closure();
    ClosureObject* read = shared->upvalues[1]->closed.as_closure();
    assert(increment->upvalues[0] == read->upvalues[0]);
    assert(!increment->upvalues[0]->is_open());

    ClosureObject* l4 = vm.stack.at(l4_slot).as_closure();
    assert(l4->upvalues.size() == 3);
    for (UpvalueObject* upvalue : l4->upvalues) {
        assert(!upvalue->is_open());
    }

    ClosureObject* get = vm.stack.at(get_slot).as_closure();
    assert(!get->upvalues[0]->is_open());
    assert(get->upvalues[0]->closed.is_int());
    assert(get->upvalues[0]->closed.as_int() == 42);
}

static void test_string_members() {
    auto program = Parser(R"(
var shortText = 'hello'
print(shortText.size)
print(shortText.sub(1, 3))
print(shortText.sub(-2))
print(shortText.sub(-4, -2))
print(shortText.sub(-100, 100))
print(shortText.sub(3, 1))
print(shortText.sub(100))
print(shortText.sub(0, -100))
print(''.sub(0))
print(shortText)

var longText = '123456789012345'
print(longText.size)
print(longText.sub(1, 13))
print(longText.sub(14))
print(longText)
print('abc'.size)

fun makeSubstring( ) {
    var captured = '123456789012345'
    fun substring( ) {
        print(captured.sub(1, 3))
        return captured
    }
    return substring
}
var substring = makeSubstring( )
print(substring( ))
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));

    assert(vm.error.empty());
    const std::vector<std::string> expected = {
        "5", "ell", "lo", "ell", "hello", "", "", "", "",
        "hello", // sub 返回新字符串，不修改接收者
        "15", "2345678901234", "5", "123456789012345", "3", "234",
        "123456789012345", // upvalue 也保持不变
    };
    assert(output.lines() == expected);
}

static void test_class_and_object_runtime() {
    auto program = Parser(R"(
fun increment(value) {
    return value + 1
}

fun makeReplacement(delta) {
    fun replacement(receiver, value) {
        return receiver.value + value + delta
    }
    return replacement
}

class Counter {
    fun init(self, value, callback) {
        self.value = value
        self.callback = callback
        return self
    }

    fun add(self, step) {
        self.value = self.value + step
        return self.value
    }

    fun callCallback(self, value) {
        return self.callback(value)
    }

    fun makeReader(self) {
        fun read() {
            return self.value
        }
        return read
    }

}

var Alias = Counter
Counter.kind = 'counter'
Alias.kind = 'shared'
Counter.combine = fun(left, right) {
    return left + right
}
var first = new Alias
var second = new Counter
print(Counter)
print(first)
print(Alias == Counter)
print(Counter.kind)
print(Alias.combine(20, 22))
print(first == first)
print(first == second)
first.init(10, increment)
second.init(10, increment)
print(first.value)
first.value = 1
print(first.add(4))
print(first.value)
print(second.value)
print(first.callCallback(41))
print(!first)
var reader = first.makeReader()
first.value = 8
print(reader())
first.extra = 'dynamic'
print(first.extra)
print(Counter.kind)
first.add = makeReplacement(1)
print(first.add(41))
print(second.add(1))

fun makeAccumulatorClass(offset) {
    class Accumulator {
        fun init(self, start) {
            self.value = start
        }

        fun add(self, step) {
            self.value = self.value + step + offset
            return self.value
        }
    }
    return Accumulator
}

var Generated = makeAccumulatorClass(10)
var generated = new Generated
generated.init(2)
Generated = null
print(generated.add(3))
print(generated.value)
return Counter, first, second
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int class_slot = compiler.compile(program);
    const int first_slot = class_slot + 1;
    const int second_slot = class_slot + 2;

    std::size_t member_call_count = 0;
    for (const Instruction instruction : vm.code) {
        if (GET_OP(instruction) != Op::CallMember)
            continue;
        ++member_call_count;
        // 新的成员调用 ABI 在编译期把 receiver 放入 base，显式参数从
        // base+1 开始；VM 不应再为了注入 receiver 而移动参数。
        assert(GET_A(instruction) == GET_B(instruction));
    }
    assert(member_call_count != 0);

    const bool called = vm.call(class_slot);
    assert(called);

    assert(vm.error.empty());
    assert(vm.stack.at(class_slot).is_class());
    assert(vm.stack.at(first_slot).is_instance());
    assert(vm.stack.at(second_slot).is_instance());
    assert(vm.stack.at(first_slot).as_instance() != vm.stack.at(second_slot).as_instance());
    assert(vm.stack.at(first_slot).as_instance()->class_value == vm.stack.at(class_slot).as_class());

    const std::vector<std::string> expected = {
        "class Counter",
        "object of Counter",
        "true",
        "shared",
        "42",
        "true",
        "false",
        "10",
        "5",
        "5",
        "10",
        "42",
        "false",
        "8",
        "dynamic",
        "shared",
        "50",
        "11",
        "15",
        "15",
    };
    assert(output.lines() == expected);
}

static void test_class_inheritance() {
    auto program = Parser(R"(
class Base {
    fun inherited(self, value) {
        return self.prefix .. value
    }

    fun selected(self) {
        return 'base'
    }
}
Base.kind = 'base static'

class Middle extends Base {
    fun selected(self) {
        return 'middle'
    }
}

class Child extends Middle {}
var child = new Child
child.prefix = 'child:'
print(child.inherited('method'))
print(child.selected())
print(Base.selected(child))
print(Child.selected(child))
var inherited = Base.inherited
print(inherited(child, 'explicit'))
print(Child.kind)

Child.kind = 'child static'
print(Child.kind)
print(Base.kind)
Base.late = 'late static'
print(Child.late)

child.inherited = fun(receiver, value) {
    return receiver.prefix .. value
}
print(child.inherited('override'))

child.callback = fun(value) {
    return value
}
print(child.callback('callback'))

return Base, Middle, Child, child
)")
                       .parse_program();

    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);
    const int result_slot = compiler.compile(program);
    assert(vm.call(result_slot));
    assert(vm.error.empty());

    ClassObject* base = vm.stack.at(result_slot).as_class();
    ClassObject* middle = vm.stack.at(result_slot + 1).as_class();
    ClassObject* child = vm.stack.at(result_slot + 2).as_class();
    ObjectInstance* instance = vm.stack.at(result_slot + 3).as_instance();
    assert(base->base == nullptr);
    assert(middle->base == base);
    assert(child->base == middle);
    assert(child->inherits_from(base));
    assert(instance->class_value == child);

    assert((output.lines() == std::vector<std::string>{
                                  "child:method",
                                  "middle",
                                  "base",
                                  "middle",
                                  "child:explicit",
                                  "base static",
                                  "child static",
                                  "base static",
                                  "late static",
                                  "child:override",
                                  "callback",
                              }));
}

static void assert_function_runtime_error(const std::string& source, const std::string& expected_error) {
    auto program = Parser(source).parse_program();
    VM vm;
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    const bool called = vm.call(chunk_slot);
    assert(!called);
    assert(vm.error.find(expected_error) != std::string::npos);
}

static void assert_array_runtime_error(const std::string& source, const std::string& expected_error) {
    auto program = Parser(source).parse_program();
    VM vm;
    register_array(vm);
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    const bool called = vm.call(chunk_slot);
    assert(!called);
    assert(vm.error.find(expected_error) != std::string::npos);
}

static void test_multiple_compile_chunks() {
    VM vm;
    StdoutCapture output;
    Compiler compiler(vm);

    auto first = Parser("print('first')").parse_program();
    auto second = Parser("print('second')").parse_program();
    const int first_slot = compiler.compile(first);
    const std::uint64_t first_entry = vm.stack.at(first_slot).as_closure()->entry;
    const int second_slot = compiler.compile(second);
    const std::uint64_t second_entry = vm.stack.at(second_slot).as_closure()->entry;

    assert(first_slot == 0);
    assert(second_slot == 1);
    assert(first_entry < second_entry);
    // first 并不在栈顶；调用它时，后面的 second closure 必须保留。
    const bool called_first = vm.call(first_slot);
    assert(called_first);
    assert(vm.stack.size() == 1);
    assert(vm.stack.at(first_slot).is_function());
    assert(vm.stack.at(first_slot).as_closure()->entry == second_entry);
    const bool called_second = vm.call(first_slot);
    assert(called_second);
    assert(vm.stack.size() == 0);
    assert((output.lines() == std::vector<std::string>{
                                  "first",
                                  "second",
                              }));

    const std::size_t code_size = vm.code.size();
    const std::size_t constant_count = vm.constants.size();
    const std::size_t function_count = vm.function_prototypes.size();
    const std::size_t class_count = vm.class_prototypes.size();
    const std::size_t member_site_count = vm.member_sites.size();
    bool failed = false;
    try {
        auto invalid = Parser(R"(
class Temporary {
    fun value(self) { return 1 }
}
print('text'.size)
var duplicate = 1
var duplicate = 2
)")
                           .parse_program();
        compiler.compile(invalid);
    } catch (const CompileError&) {
        failed = true;
    }
    assert(failed);
    assert(vm.code.size() == code_size);
    assert(vm.constants.size() == constant_count);
    assert(vm.function_prototypes.size() == function_count);
    assert(vm.class_prototypes.size() == class_count);
    assert(vm.member_sites.size() == member_site_count);
    assert(vm.stack.size() == 0);

    auto returning = Parser("return 42").parse_program();
    const int result_slot = compiler.compile(returning);
    assert(vm.stack.at(result_slot).is_function());
    const bool called_returning = vm.call(result_slot);
    assert(called_returning);
    assert(vm.stack.size() == result_slot + 1);
    assert(vm.stack.at(result_slot).is_int());
    assert(vm.stack.at(result_slot).as_int() == 42);
}

static void test_vm_globals() {
    VM vm;
    StdoutCapture output;
    const Value* initial_version = vm.find_global(VERSION_GLOBAL_NAME);
    assert(initial_version != nullptr);
    assert(initial_version->is_string());
    const std::string expected_version(initial_version->as_string_view());
    assert(expected_version.find("alang 0.1.0 (") == 0);
    assert(expected_version.find("] on ") != std::string::npos);

    auto program = Parser(R"(
print(__version__)
fun readVersion() { return __version__ }
print(readVersion())
var __version__ = 'local'
print(__version__)
)")
                       .parse_program();

    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);

    bool has_get_global = false;
    for (const Instruction instruction : vm.code) {
        has_get_global = has_get_global || GET_OP(instruction) == Op::GetGlobal;
    }
    assert(has_get_global);
    assert(vm.call(chunk_slot));

    assert((output.lines() == std::vector<std::string>{
                                  expected_version,
                                  expected_version,
                                  "local",
                              }));

    bool assignment_failed = false;
    try {
        auto assignment = Parser("__version__ = 'changed'").parse_program();
        compiler.compile(assignment);
    } catch (const CompileError& error) {
        assignment_failed = std::string(error.what()) == "cannot assign to global '__version__'";
    }
    assert(assignment_failed);
    const Value* unchanged_version = vm.find_global(VERSION_GLOBAL_NAME);
    assert(unchanged_version != nullptr);
    assert(unchanged_version->as_string_view() == expected_version);
}

static void test_builtin_print() {
    VM vm;
    StdoutCapture output;
    const Value* print = vm.find_global(PRINT_GLOBAL_NAME);
    assert(print != nullptr);
    assert(print->type == ValueType::CFunction);
    assert(print->is_c_function());
    assert(print->as_c_function() == builtin_print);
    assert(print->as_closure()->arity == 1);
    const std::string print_name = print_text(*print);
    assert(print_name.rfind("cfunction@0x", 0) == 0);
    assert(value_text(*print) == "type=cfunction " + print_name);

    auto program = Parser(R"(
var result = print('hello from alang')
print(result)
print(print)
)")
                       .parse_program();
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));
    assert(vm.error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "hello from alang",
                                  "null",
                                  print_name,
                              }));

    vm.stack.push(*print);
    Value bytes = Value::from_bytes(vm.allocate<BytesObject>(std::vector<std::uint8_t>{1, 2, 3}));
    vm.stack.push(bytes);
    assert(vm.call(0, 1));
    assert(vm.stack.size() == 0);
    assert(output.lines().back() == "[3 bytes]");
}

static void test_builtin_array() {
    VM vm;
    StdoutCapture output;
    assert(vm.find_global(ARRAY_GLOBAL_NAME) == nullptr);
    register_array(vm);
    const Value* array_class = vm.find_global(ARRAY_GLOBAL_NAME);
    assert(array_class != nullptr);
    assert(array_class->is_class());
    assert(!array_class->as_class()->newable);
    assert(array_class->as_class()->find_field("create") != nullptr);
    assert(array_class->as_class()->find_method("resize") != nullptr);

    auto program = Parser(R"(
var values = array.create()
print(values)
print(values.size())
values.push('first')
values.push(fun() { return 'callback' })
class Item {}
var item = new Item
item.name = 'object'
values.push(item)
values.resize(5)
print(values.size())
print(values.get(3))
print(values.get(4))
print(values.get(2).name)
values.set(2, 'third')
var alias = values
alias.set(0, 'changed')
print(values.get(0))
var callback = values.get(1)
print(callback())
values.resize(2)
print(values.size())
print(values.get(1)())
values.clear()
print(values.size())
array.push(values, 'explicit native')
print(values.get(0))
var native_get = array.get
print(native_get(values, 0))
)")
                       .parse_program();

    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));
    assert(vm.error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "object of array",
                                  "0",
                                  "5",
                                  "null",
                                  "null",
                                  "object",
                                  "changed",
                                  "callback",
                                  "2",
                                  "callback",
                                  "0",
                                  "explicit native",
                                  "explicit native",
                              }));
}

static void test_class_temporary_root_during_method_allocation() {
    VM vm;
    StdoutCapture output;
    auto program = Parser(R"(
class Counter {
    fun value(self) { return 42 }
}
var counter = new Counter
print(counter.value())
)")
                       .parse_program();

    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    vm.gc.set_next_collection(vm.gc.allocated_bytes() + sizeof(ClassObject));
    assert(vm.call(chunk_slot));
    assert(vm.error.empty());
    assert((output.lines() == std::vector<std::string>{"42"}));
}

static void test_c_function_method_override() {
    VM vm;
    StdoutCapture output;
    Value native = vm.make_c_function(native_method_echo, 2);
    vm.define_global("nativeEcho", native);

    auto program = Parser(R"(
class Printer {
    fun echo(self, value) { return 'bytecode' }
}
var printer = new Printer
printer.echo = nativeEcho
print(printer.echo('native'))
)")
                       .parse_program();
    Compiler compiler(vm);
    const int chunk_slot = compiler.compile(program);
    assert(vm.call(chunk_slot));
    assert(vm.error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "native",
                              }));
}

static void test_compile_errors() {
    bool undefined = false;
    try {
        auto statement = Parser("missing = 1").parse_statement();
        VM vm;
        Compiler compiler(vm);
        compiler.compile(*statement);
    } catch (const CompileError&) {
        undefined = true;
    }
    assert(undefined);

    bool redeclared = false;
    try {
        auto program = Parser("var value = 1; var value = 2").parse_program();
        VM vm;
        Compiler compiler(vm);
        compiler.compile(program);
    } catch (const CompileError&) {
        redeclared = true;
    }
    assert(redeclared);

    bool duplicate_declaration = false;
    try {
        auto statement = Parser("var value, value = 1, 2").parse_statement();
        VM vm;
        Compiler compiler(vm);
        compiler.compile(*statement);
    } catch (const CompileError&) {
        duplicate_declaration = true;
    }
    assert(duplicate_declaration);

    for (const char* source : {"break", "continue"}) {
        bool outside_loop = false;
        try {
            auto statement = Parser(source).parse_statement();
            VM vm;
            Compiler compiler(vm);
            compiler.compile(*statement);
        } catch (const CompileError&) {
            outside_loop = true;
        }
        assert(outside_loop);
    }

    bool duplicate_parameter = false;
    try {
        auto statement = Parser("fun invalid(value, value) { return value }").parse_statement();
        VM vm;
        Compiler compiler(vm);
        compiler.compile(*statement);
    } catch (const CompileError&) {
        duplicate_parameter = true;
    }
    assert(duplicate_parameter);

    for (const char* source : {
             "var value = ...",
             "fun invalid() { return ... }",
         }) {
        bool varargs_outside_variadic_function = false;
        try {
            auto statement = Parser(source).parse_statement();
            VM vm;
            Compiler compiler(vm);
            compiler.compile(*statement);
        } catch (const CompileError&) {
            varargs_outside_variadic_function = true;
        }
        assert(varargs_outside_variadic_function);
    }

    for (const char* source : {
             "class Bad { fun value(self) { return 1 }; fun value(self) { return 2 } }",
         }) {
        bool invalid_class = false;
        try {
            auto statement = Parser(source).parse_statement();
            VM vm;
            Compiler compiler(vm);
            compiler.compile(*statement);
        } catch (const CompileError&) {
            invalid_class = true;
        }
        assert(invalid_class);
    }

    bool missing_receiver = false;
    try {
        auto statement = Parser("class Bad { fun method() { return 1 } }").parse_statement();
        VM vm;
        Compiler compiler(vm);
        compiler.compile(*statement);
    } catch (const CompileError& exception) {
        missing_receiver = std::string(exception.what()) == "method 'method' must declare a receiver parameter";
    }
    assert(missing_receiver);
}

int main() {
    test_compile_and_run_program();
    test_boolean_operations();
    test_number_cannot_convert_to_bool();
    test_object_boolean_conversion();
    test_if_statement();
    test_while_break_and_continue();
    test_nested_while();
    test_function_definition_and_call();
    test_flexible_function_arguments();
    test_variadic_functions_and_forwarding();
    test_variadic_c_functions_and_methods();
    test_recursive_function();
    test_function_implicit_return_and_call_statement();
    test_anonymous_functions();
    test_multiple_assignment_and_returns();
    test_multiple_variable_declaration();
    test_lua_style_closures_and_multilevel_upvalues();
    test_string_members();
    test_class_and_object_runtime();
    test_class_inheritance();
    test_multiple_compile_chunks();
    test_vm_globals();
    test_builtin_print();
    test_builtin_array();
    test_class_temporary_root_during_method_allocation();
    test_c_function_method_override();
    assert_bool_runtime_error("if ( 1 ) { print(true) }");
    assert_bool_runtime_error("while ( 1 ) { break }");
    assert_function_runtime_error("var value = 1; value( )", "call target must be function");
    assert_function_runtime_error("print('text'.missing)", "string has no member 'missing'");
    assert_function_runtime_error("print(1.size)", "int has no member 'size'");
    assert_function_runtime_error("print('text'.sub)", "member 'sub' is a method and must be called");
    assert_function_runtime_error("print('text'.size())", "member 'size' is not callable");
    assert_function_runtime_error("print('text'.sub())", "string.sub expects 1 or 2 arguments");
    assert_function_runtime_error("print('text'.sub(1, 2, 3))", "string.sub expects 1 or 2 arguments");
    assert_function_runtime_error("print('text'.sub('1'))", "string.sub indices must be int");
    assert_function_runtime_error("print('text'.sub(1, false))", "string.sub indices must be int");
    assert_function_runtime_error("var NotClass = 1; var object = new NotClass", "new expects class value, got int");
    assert_function_runtime_error("var NotClass = 1; class Item extends NotClass {}",
        "extends expects class value, got int");
    assert_function_runtime_error("class Item {}; print(Item.missing)", "class Item has no member 'missing'");
    assert_function_runtime_error("class Item {}; Item.value = 2; Item.value()", "member 'value' is not callable");
    assert_function_runtime_error("class Item {}; Item.value = 2; var item = new Item; print(item.value)",
        "object Item has no member 'value'");
    assert_function_runtime_error("class Item {}; var item = new Item; print(item.missing)", "has no member 'missing'");
    assert_function_runtime_error("class Item { fun get(self) { return 1 } }; var item = new Item; print(item.get)",
        "member 'get' is a method and must be called");
    assert_function_runtime_error("class Item {}; var item = new Item; item.value = 1; print(item.value())",
        "member 'value' is not callable");
    assert_function_runtime_error(
        "class Item { fun init(self) { self.called = true } }; var item = new Item; print(item.called)",
        "has no member 'called'");
    assert_array_runtime_error("var value = new array", "class array cannot be used with new");
    assert_array_runtime_error("class NativeArray extends array {}; var value = new NativeArray",
        "class NativeArray cannot be used with new");
    assert_array_runtime_error("var value = array.create(); value.get(0)", "array.get index out of range");
    assert_array_runtime_error("var value = array.create(); value.push(1); value.set(-1, 2)",
        "array.set index out of range");
    assert_array_runtime_error("var value = array.create(); value.push(1); value.get(0.0)",
        "array.get index must be int");
    assert_array_runtime_error("var value = array.create(); value.resize(-1)",
        "array.resize size must be non-negative");
    assert_array_runtime_error("var value = array.create(); value.resize(1.5)", "array.resize size must be int");
    test_compile_errors();
    return 0;
}
