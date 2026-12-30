#include "alang/compiler.h"
#include "alang/debug.h"
#include "alang/loader.h"
#include "alang/vm.h"
#include "alang/array.h"
#include "stdlib/bytes.h"
#include "stdlib/io.h"
#include "stdlib/math.h"
#include "stdlib/os.h"
#include "stdlib/range.h"
#include "stdlib/stdlib.h"
#include "stdlib/time.h"
#include "stdout_capture.h"
#include "test_aux.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace alang;
using alang::test::dofile;
using alang::test::loadfile;
using alang::test::StdoutCapture;

static CompiledUnit& compiled_unit(VM& vm, int slot) {
    assert(vm.current_thread()->stack.at(slot).is_bytecode_function());
    CompiledUnit* unit = vm.current_thread()->stack.at(slot).as_closure()->unit;
    assert(unit != nullptr);
    return *unit;
}

template <typename T> static std::vector<T> copied(const T* values, std::size_t count) {
    return count == 0 ? std::vector<T>{} : std::vector<T>(values, values + count);
}

static void assert_nested_runtime_trace(std::string_view trace, std::string_view source_name) {
    const std::string prefix(source_name);
    assert(trace.find(prefix + ":2: division by zero") == 0);
    const std::size_t traceback = trace.find("stack traceback:");
    const std::size_t leaf = trace.find(prefix + ":2: in function 'leaf'");
    const std::size_t middle = trace.find(prefix + ":5: in function 'middle'");
    const std::size_t outer = trace.find(prefix + ":8: in function 'outer'");
    const std::size_t chunk = trace.find(prefix + ":10: in chunk");
    assert(traceback != std::string_view::npos);
    assert(leaf != std::string_view::npos);
    assert(middle != std::string_view::npos);
    assert(outer != std::string_view::npos);
    assert(chunk != std::string_view::npos);
    assert(traceback < leaf);
    assert(leaf < middle);
    assert(middle < outer);
    assert(outer < chunk);
}

static int native_method_echo(VM& vm) {
    assert(vm.current_thread()->stack.local(0).is_instance());
    assert(vm.current_thread()->stack.local(1).is_string());
    vm.current_thread()->stack.set_local(0, vm.current_thread()->stack.local(1));
    return 1;
}

static int native_iterator_value = 0;

static int native_iterator(VM& vm) {
    ++native_iterator_value;
    if (native_iterator_value > 2) {
        return 0;
    }
    vm.current_thread()->stack.set_local(0,
        native_iterator_value == 1 ? Value::null() : Value(static_cast<std::int64_t>(native_iterator_value)));
    return 1;
}

static void test_compile_and_run_program() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int total_slot = loadfile(compiler, "compiler/compile_and_run.al");
    assert(vm.call(total_slot));

    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(total_slot).is_int());
    assert(vm.current_thread()->stack.local(total_slot).as_int() == 15);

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

static void test_multiline_delimiters() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int slot = loadfile(compiler, "compiler/multiline_delimiters.al");
    assert(vm.call(slot));
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(slot).is_int());
    assert(vm.current_thread()->stack.local(slot).as_int() == 42);
    assert((output.lines() == std::vector<std::string>{"42"}));
}

static void test_decoded_literals() {
    VM vm;
    register_standard_library(vm);
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int slot = loadfile(compiler, "compiler/literals.al");
    assert(vm.call(slot));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{"line one", "line two", "literals ok"}));

    // The stack roots the returned strings across collection, including embedded NUL.
    vm.gc.collect();
    const auto& stack = vm.current_thread()->stack;
    assert(stack.at(slot).as_string_view() == std::string_view("a\0b\xff", 4));
    constexpr char long_string[] = "a long string with\0embedded NUL";
    assert(stack.at(slot + 1).as_string_view() == std::string_view(long_string, sizeof(long_string) - 1));
    assert(stack.at(slot + 2).as_int() == 9007199254740993LL);
    assert(stack.at(slot + 3).as_float() == 0.125);

    const struct {
        const char* filename;
        std::size_t column;
    } errors[] = {
        {"compiler/invalid_numeric_literal.al", 15},
        {"compiler/invalid_string_escape.al", 15},
    };
    for (const auto& item : errors) {
        const auto path = std::filesystem::path(__FILE__).parent_path() / "scripts" / item.filename;
        bool rejected = false;
        try {
            vm.loadfile(path.string());
        } catch (const ParseError& error) {
            rejected = true;
            assert(error.line() == 2 && error.column() == item.column);
            assert(std::string_view(error.what()).find(std::filesystem::weakly_canonical(path).string()) !=
                   std::string_view::npos);
        }
        assert(rejected);
    }
}

static void test_boolean_operations() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/boolean_operations.al"));

    assert(vm.current_thread()->error.empty());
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

static void assert_bool_runtime_error(std::string_view filename) {
    VM vm;
    assert(!dofile(vm, filename));

    assert(vm.current_thread()->error.trace_text().find("number cannot be converted to bool") != std::string::npos);
}

static void test_number_cannot_convert_to_bool() {
    assert_bool_runtime_error("compiler/runtime_errors/bool_not_int.al");
    assert_bool_runtime_error("compiler/runtime_errors/bool_not_float.al");
    assert_bool_runtime_error("compiler/runtime_errors/bool_and_int.al");
    assert_bool_runtime_error("compiler/runtime_errors/bool_or_int.al");
}

static void test_object_boolean_conversion() {
    VM vm;
    const char* error = nullptr;

    Value object = Value::from_class(vm.allocate<ClassObject>("Example"));
    Value object_result = bool_eval(object, error);
    assert(error == nullptr);
    assert(object_result.is_bool() && object_result.as_bool());
}

static void test_conditional_expression_and_bool_metamethod() {
    VM vm;
    register_array(vm);
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/conditional_expression.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "yes", "no", "2", "2", "1", "10", "2", "2", "11", "1", "14", "2", "6",
                                  "4", "off", "on", "true", "false", "not override", "1", "2", "false", "true",
                                  "2", "2", "1", "[1, 2, 3]", "8\tnull",
                              }));

    const auto expect_error = [](std::string_view file, std::string_view text) {
        VM failed_vm;
        assert(!dofile(failed_vm, file));
        assert(failed_vm.current_thread()->error.trace_text().find(text) != std::string::npos);
    };
    expect_error("compiler/runtime_errors/bool_metamethod_non_function.al", "'__bool' field must be function");
    expect_error("compiler/runtime_errors/bool_metamethod_non_bool.al", "'__bool' must return bool");
    expect_error("compiler/runtime_errors/conditional_numeric_condition.al", "number cannot be converted to bool");
}

static void test_null_coalescing() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/null_coalescing.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "false", "", "0", "fallback", "object", "0", "0", "0", "17", "1",
                                  "false", "1", "17", "2", "false", "2", "7", "5", "9", "1",
                              }));
}

static void test_if_statement() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int result_slot = loadfile(compiler, "compiler/if_statement.al");
    assert(vm.call(result_slot));

    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(result_slot).is_int());
    assert(vm.current_thread()->stack.local(result_slot).as_int() == 2);
    const std::vector<std::string> expected = {
        "2",
        "else",
        "nested",
    };
    assert(output.lines() == expected);
}

static void test_block_scopes_and_closed_upvalues() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int chunk = loadfile(compiler, "compiler/block_scopes.al");
    CompiledUnit& unit = compiled_unit(vm, chunk);

    std::size_t close_count = 0;
    for (const RuntimeFunctionPrototype& prototype :
        copied(unit.function_prototypes, unit.function_prototype_count)) {
        for (const Instruction instruction : copied(prototype.code, prototype.code_size)) {
            if (GET_OP(instruction) == Op::CloseUpvalues)
                ++close_count;
        }
    }
    assert(close_count >= 4);
    assert(vm.call(chunk));
    assert(vm.current_thread()->error.empty());

    const std::vector<std::string> expected = {
        "standalone-inner",
        "standalone-outer",
        "standalone-captured",
        "if",
        "outer",
        "null",
        "outer-init",
        "elseif",
        "inner",
        "parameter",
        "41",
        "42",
        "120",
        "0",
        "1",
        "break",
    };
    assert(output.lines() == expected);

    VM no_capture_vm;
    Compiler no_capture_compiler(no_capture_vm);
    const int no_capture_chunk = no_capture_compiler.compile(Parser(R"(
if (true) {
    var local = 1
    var copy = local
}
{
    var local = 3
    var copy = local
}
while (false) {
    var local = 2
}
while (true) {
    break
}
)")
            .parse_program());
    CompiledUnit& no_capture_unit = compiled_unit(no_capture_vm, no_capture_chunk);
    for (const RuntimeFunctionPrototype& prototype :
        copied(no_capture_unit.function_prototypes, no_capture_unit.function_prototype_count)) {
        for (const Instruction instruction : copied(prototype.code, prototype.code_size)) {
            assert(GET_OP(instruction) != Op::CloseUpvalues);
        }
    }
    assert(no_capture_vm.call(no_capture_chunk));
    assert(no_capture_vm.current_thread()->error.empty());
}

static void test_returns_close_upvalues_only_when_compiled() {
    VM plain_vm;
    Compiler plain_compiler(plain_vm);
    const int plain_chunk = plain_compiler.compile(Parser(R"(
fun identity(value) { return value }
return identity(42)
)")
            .parse_program());
    CompiledUnit& plain_unit = compiled_unit(plain_vm, plain_chunk);
    for (const RuntimeFunctionPrototype& prototype :
        copied(plain_unit.function_prototypes, plain_unit.function_prototype_count)) {
        for (const Instruction instruction : copied(prototype.code, prototype.code_size)) {
            assert(GET_OP(instruction) != Op::CloseUpvalues);
        }
    }
    assert(plain_vm.call(plain_chunk));
    assert(plain_vm.current_thread()->stack.at(plain_chunk).as_int() == 42);

    VM captured_vm;
    Compiler captured_compiler(captured_vm);
    const int captured_chunk = captured_compiler.compile(Parser(R"(
fun choose(first) {
    var value = 41
    if (first) { return value }
    var get = fun() { return value }
    return get
}
return choose(true)
)")
            .parse_program());

    bool found_deferred_close = false;
    CompiledUnit& captured_unit = compiled_unit(captured_vm, captured_chunk);
    for (const RuntimeFunctionPrototype& prototype :
        copied(captured_unit.function_prototypes, captured_unit.function_prototype_count)) {
        for (const Instruction instruction : copied(prototype.code, prototype.code_size)) {
            if (GET_OP(instruction) != Op::Jump) {
                continue;
            }
            const std::size_t target = static_cast<std::size_t>(GET_Ax(instruction));
            if (target + 1 < prototype.code_size && GET_OP(prototype.code[target]) == Op::CloseUpvalues &&
                GET_OP(prototype.code[target + 1]) == Op::ReturnValue) {
                found_deferred_close = true;
            }
        }
    }
    assert(found_deferred_close);
    assert(captured_vm.call(captured_chunk));
    assert(captured_vm.current_thread()->error.empty());
    assert(captured_vm.current_thread()->stack.at(captured_chunk).as_int() == 41);
}

static void test_runtime_error_unwind_closes_upvalues() {
    VM vm;
    register_array(vm);
    Compiler compiler(vm);
    const int chunk = compiler.compile(Parser(R"(
var holder = array.create()
fun fail() {
    var value = 42
    holder.push(fun() { return value })
    return 1 / 0
}
return holder, fail
)")
            .parse_program());
    assert(vm.call(chunk));
    assert(vm.current_thread()->error.empty());

    ArrayObject* holder = static_cast<ArrayObject*>(vm.current_thread()->stack.at(chunk).as_instance());
    assert(vm.call(chunk + 1) == false);
    assert(vm.current_thread()->error.trace_text().find("division by zero") != std::string::npos);
    assert(holder->elements.size() == 1);
    ClosureObject* saved = holder->elements[0].as_closure();
    assert(saved->upvalue_count == 1);
    assert(!saved->upvalues[0]->is_open());
    assert(saved->upvalues[0]->closed.as_int() == 42);
}

static void test_register_reuse() {
    const auto run_int = [](const std::string& source, std::int64_t expected) {
        VM vm;
        Compiler compiler(vm);
        const int chunk = compiler.compile(Parser(source).parse_program());
        assert(vm.call(chunk));
        assert(vm.current_thread()->error.empty());
        assert(vm.current_thread()->stack.local(chunk).is_int());
        assert(vm.current_thread()->stack.local(chunk).as_int() == expected);
    };

    std::string long_expression = "return 1";
    for (int i = 1; i < 400; ++i) {
        long_expression += " + 1";
    }
    run_int(long_expression, 400);

    std::string many_statements = "var total = 0\n";
    for (int i = 0; i < 400; ++i) {
        many_statements += "total = total + 1\n";
    }
    many_statements += "return total\n";
    run_int(many_statements, 400);

    std::string many_scopes = "var total = 0\n";
    for (int i = 0; i < 300; ++i) {
        many_scopes += "{ var local = 1; total = total + local }\n";
    }
    many_scopes += "return total\n";
    run_int(many_scopes, 300);

    std::string many_arguments = "fun take(...) { return ... }\nreturn take(";
    for (int i = 0; i < 200; ++i) {
        if (i != 0)
            many_arguments += ",";
        many_arguments += std::to_string(i + 1);
    }
    many_arguments += ")\n";
    run_int(many_arguments, 1);

    std::string fixed_arguments = "fun takeFixed(";
    for (int i = 0; i < 200; ++i) {
        if (i != 0)
            fixed_arguments += ",";
        fixed_arguments += "value" + std::to_string(i);
    }
    fixed_arguments += ") { return value0 + value99 + value199 }\nreturn takeFixed(";
    for (int i = 0; i < 200; ++i) {
        if (i != 0)
            fixed_arguments += ",";
        fixed_arguments += std::to_string(i + 1);
    }
    fixed_arguments += ")\n";
    run_int(fixed_arguments, 301);

    std::string member_arguments = "class Picker { fun pick(receiver";
    for (int i = 0; i < 199; ++i) {
        member_arguments += ",value" + std::to_string(i);
    }
    member_arguments += ") { return value0 + value98 + value198 } }\nvar picker = new Picker\nreturn picker.pick(";
    for (int i = 0; i < 199; ++i) {
        if (i != 0)
            member_arguments += ",";
        member_arguments += std::to_string(i + 1);
    }
    member_arguments += ")\n";
    run_int(member_arguments, 299);

    VM closure_vm;
    Compiler closure_compiler(closure_vm);
    const int closure_chunk = closure_compiler.compile(Parser(R"(
var first = null
var second = null
{
    var value = 11
    first = fun() { return value }
}
{
    var value = 22
    second = fun() { return value }
}
return first(), second()
)")
            .parse_program());
    assert(closure_vm.call(closure_chunk));
    assert(closure_vm.current_thread()->error.empty());
    assert(closure_vm.current_thread()->stack.local(closure_chunk).as_int() == 11);
    assert(closure_vm.current_thread()->stack.local(closure_chunk + 1).as_int() == 22);

    VM evaluation_vm;
    Compiler evaluation_compiler(evaluation_vm);
    const int evaluation_chunk = evaluation_compiler.compile(Parser(R"(
var value = 10
fun changeValue() {
    value = 20
    return 1
}

fun first(argument) { return 'first' }
fun second(argument) { return 'second' }
fun changeFunction() {
    first = second
    return 0
}

fun keepFirst(left, right) { return left }
var arithmetic = value + changeValue()
var called = first(changeFunction())
value = 30
var argument = keepFirst(value, changeValue())
return arithmetic, called, argument
)")
            .parse_program());
    assert(evaluation_vm.call(evaluation_chunk));
    assert(evaluation_vm.current_thread()->error.empty());
    assert(evaluation_vm.current_thread()->stack.local(evaluation_chunk).as_int() == 11);
    assert(evaluation_vm.current_thread()->stack.local(evaluation_chunk + 1).as_string_view() == "first");
    assert(evaluation_vm.current_thread()->stack.local(evaluation_chunk + 2).as_int() == 30);
}

static void test_target_registers_and_constant_reuse() {
    VM expression_vm;
    Compiler expression_compiler(expression_vm);
    const int expression_chunk = expression_compiler.compile(Parser("return 1 + 2").parse_program());
    const RuntimeFunctionPrototype& expression_function =
        compiled_unit(expression_vm, expression_chunk).function_prototypes[0];
    for (const Instruction instruction : copied(expression_function.code, expression_function.code_size)) {
        assert(GET_OP(instruction) != Op::Move);
    }
    assert(expression_vm.call(expression_chunk));
    assert(expression_vm.current_thread()->error.empty());
    assert(expression_vm.current_thread()->stack.local(expression_chunk).as_int() == 3);

    VM constants_vm;
    const std::size_t permanent_objects = constants_vm.gc.object_count();
    Compiler constants_compiler(constants_vm);
    const int constants_chunk = constants_compiler.compile(Parser(R"(
var integer1 = 1
var integer2 = 1
var immediate_sub = integer1 - 1
var immediate_compare = integer1 <= 1
var large_integer1 = 70000
var large_integer2 = 70000
var float1 = 1.5
var float2 = 1.5
var short1 = 'same'
var short2 = 'same'
var long1 = 'a repeated string constant'
var long2 = 'a repeated string constant'
return integer1 + integer2
)")
            .parse_program());

    const RuntimeFunctionPrototype& constants_function =
        compiled_unit(constants_vm, constants_chunk).function_prototypes[0];
    int null_constants = 0;
    int small_integer_constants = 0;
    int large_integer_constants = 0;
    int float_constants = 0;
    int short_string_constants = 0;
    int long_string_constants = 0;
    for (std::size_t i = 0; i < constants_function.constant_count; ++i) {
        const Value& constant = constants_function.constants[i];
        null_constants += constant.is_null() && constants_function.constant_strings[i] == nullptr ? 1 : 0;
        small_integer_constants += constant.is_int() && constant.as_int() == 1 ? 1 : 0;
        large_integer_constants += constant.is_int() && constant.as_int() == 70000 ? 1 : 0;
        float_constants += constant.is_float() && constant.as_float() == 1.5 ? 1 : 0;
        short_string_constants += constant.is_string() && constant.as_string_view() == "same" ? 1 : 0;
        const RuntimeStringLiteral* literal = constants_function.constant_strings[i];
        long_string_constants += literal != nullptr && literal->view() == "a repeated string constant" ? 1 : 0;
        assert(constants_function.constant_hashes[i] == 0);
    }
    assert(null_constants == 1);
    assert(small_integer_constants == 0);
    assert(large_integer_constants == 1);
    assert(float_constants == 1);
    assert(short_string_constants == 1);
    assert(long_string_constants == 1);
    assert(constants_function.constant_count == 5);
    const std::size_t load_one_count =
        static_cast<std::size_t>(std::count_if(constants_function.code, constants_function.code + constants_function.code_size,
            [](Instruction instruction) { return GET_OP(instruction) == Op::LoadInt && GET_Bx(instruction) == 1; }));
    assert(load_one_count == 2);
    assert(std::count_if(constants_function.code, constants_function.code + constants_function.code_size,
               [](Instruction instruction) { return GET_OP(instruction) == Op::Sub && GET_K(instruction) && GET_C(instruction) == 1; }) == 1);
    assert(std::count_if(constants_function.code, constants_function.code + constants_function.code_size,
               [](Instruction instruction) { return GET_OP(instruction) == Op::Le && GET_K(instruction) && GET_C(instruction) == 1; }) == 1);
    // Builder 的堆字符串等待 GC；运行期 unit 只持有自身的字符串池和 closure。
    assert(constants_vm.gc.object_count() == permanent_objects + 4);
    constants_vm.gc.collect();
    assert(constants_vm.gc.object_count() == permanent_objects + 2);
    const CompiledUnit& packed = compiled_unit(constants_vm, constants_chunk);
    const RuntimeFunctionPrototype& packed_root = packed.function_prototypes[0];
    const auto packed_long = std::find_if(packed_root.constant_strings,
        packed_root.constant_strings + packed_root.constant_count,
        [](const RuntimeStringLiteral* item) {
            return item != nullptr && item->view() == "a repeated string constant";
        });
    assert(packed_long != packed_root.constant_strings + packed_root.constant_count);
    assert(packed_root.promoted_strings[packed_long - packed_root.constant_strings] == nullptr);

    assert(constants_vm.call(constants_chunk));
    assert(constants_vm.current_thread()->error.empty());
    assert(constants_vm.current_thread()->stack.local(constants_chunk).as_int() == 2);
}

static void test_prehashed_lookup_constants() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int chunk = compiler.compile(Parser(R"(
var obj = {.name: 'stored value'}
obj.method = fun() { return 7 }
var unused = 'ordinary long string literal'
var field = obj.name
var direct = obj.method()
fun forward(...) { return obj.method(...) }
var result = forward()
print(field)
return result
)")
            .parse_program());
    const CompiledUnit& unit = compiled_unit(vm, chunk);
    bool member_read = false;
    bool member_call = false;
    bool vararg_member_call = false;
    bool global_read = false;
    bool unused_string = false;
    for (const RuntimeFunctionPrototype& prototype : copied(unit.function_prototypes, unit.function_prototype_count)) {
        std::vector<bool> lookup_names(prototype.constant_count, false);
        for (std::size_t i = 0; i < prototype.code_size; ++i) {
            const Instruction instruction = prototype.code[i];
            switch (GET_OP(instruction)) {
                case Op::GetMemberConst:
                    lookup_names[GET_Bx(instruction)] = true;
                    member_read = true;
                    break;
                case Op::GetGlobalConst:
                    lookup_names[GET_Bx(instruction)] = true;
                    global_read = true;
                    break;
                case Op::CallMember:
                case Op::CallMemberVararg:
                    assert(GET_K(instruction));
                    lookup_names[GET_B(instruction)] = true;
                    member_call |= GET_OP(instruction) == Op::CallMember;
                    vararg_member_call |= GET_OP(instruction) == Op::CallMemberVararg;
                    break;
                default: break;
            }
        }
        for (std::size_t i = 0; i < prototype.constant_count; ++i) {
            const RuntimeStringLiteral* literal = prototype.constant_strings[i];
            const Value& constant = prototype.constants[i];
            if (!lookup_names[i]) {
                assert(prototype.constant_hashes[i] == 0);
                unused_string |= literal != nullptr || constant.is_string();
            } else {
                const std::string_view name = literal == nullptr ? constant.as_string_view() : literal->view();
                assert(prototype.constant_hashes[i] == ValueHash{}(name));
            }
        }
    }
    assert(member_read && member_call && vararg_member_call && global_read && unused_string);
    assert(vm.call(chunk));
    assert(vm.current_thread()->stack.at(chunk).as_int() == 7);
    assert((output.lines() == std::vector<std::string>{"stored value"}));
}

static void test_immediate_and_direct_test() {
    VM vm;
    Compiler compiler(vm);
    const int slot = loadfile(compiler, "compiler/immediate_and_direct_test.al");
    const RuntimeFunctionPrototype& function = compiled_unit(vm, slot).function_prototypes[0];
    int direct_tests = 0;
    int immediate_operations = 0;
    for (std::size_t i = 0; i < function.code_size; ++i) {
        const Instruction instruction = function.code[i];
        const Op op = GET_OP(instruction);
        if (op == Op::TestCompare) {
            ++direct_tests;
            assert(i + 1 < function.code_size && GET_OP(function.code[i + 1]) == Op::Jump);
        }
        if (GET_K(instruction) && ((op >= Op::Add && op <= Op::Shr) || (op >= Op::Eq && op <= Op::Ge)))
            ++immediate_operations;
    }
    assert(direct_tests >= 10);
    assert(immediate_operations >= 18);
    for (const Op operation : {Op::Add, Op::Sub, Op::Mul, Op::Div, Op::IDiv, Op::Mod, Op::BitAnd,
             Op::BitOr, Op::BitXor, Op::Shl, Op::Shr, Op::Eq, Op::Ne, Op::Lt, Op::Le, Op::Gt, Op::Ge}) {
        assert(std::any_of(function.code, function.code + function.code_size,
            [operation](Instruction instruction) { return GET_OP(instruction) == operation && GET_K(instruction); }));
    }
    for (int comparison = 0; comparison < 6; ++comparison) {
        assert(std::any_of(function.code, function.code + function.code_size, [comparison](Instruction instruction) {
            return GET_OP(instruction) == Op::TestCompare && GET_A(instruction) % 6 == comparison;
        }));
    }

    assert(vm.call(slot));
    assert(vm.current_thread()->error.empty());
    const auto& stack = vm.current_thread()->stack;
    const std::int64_t integers[] = {10, 2, 12, 8, 20, 2, 2, 2, 2, 11, 9, 20, 5};
    for (std::size_t i = 0; i < std::size(integers); ++i) {
        assert(stack.local(slot + static_cast<int>(i)).is_int());
        assert(stack.local(slot + static_cast<int>(i)).as_int() == integers[i]);
    }
    const bool comparisons[] = {true, false, false, true, false, true};
    for (std::size_t i = 0; i < std::size(comparisons); ++i)
        assert(stack.local(slot + 13 + static_cast<int>(i)).as_bool() == comparisons[i]);
    assert(stack.local(slot + 19).as_float() == 3.5);
    assert(stack.local(slot + 20).as_int() == 266);
    assert(stack.local(slot + 21).as_int() == 9);
}

static void test_packed_string_escape() {
    VM vm;
    vm.gc.set_next_collection(0);
    const int chunk = vm.loadstring("return 'a long literal returned after its compiled unit is collected'");
    const CompiledUnit* unit = &compiled_unit(vm, chunk);
    const auto inside_unit = [unit](const void* pointer) {
        const auto address = reinterpret_cast<std::uintptr_t>(pointer);
        const auto begin = reinterpret_cast<std::uintptr_t>(unit);
        return address >= begin && address - begin < unit->gc_size;
    };
    const RuntimeFunctionPrototype& prototype = unit->function_prototypes[0];
    assert(inside_unit(unit->source_name));
    assert(inside_unit(unit->function_prototypes));
    assert(inside_unit(prototype.code));
    assert(inside_unit(prototype.lines));
    assert(inside_unit(prototype.constants));
    assert(inside_unit(prototype.constant_strings));
    assert(inside_unit(prototype.constant_hashes));
    const auto literal = std::find_if(prototype.constant_strings,
        prototype.constant_strings + prototype.constant_count,
        [](const RuntimeStringLiteral* item) { return item != nullptr; });
    assert(literal != prototype.constant_strings + prototype.constant_count);
    assert(inside_unit(*literal));
    assert(vm.call(chunk));
    const Value escaped = vm.current_thread()->stack.at(chunk);
    assert(escaped.as_string_view() == "a long literal returned after its compiled unit is collected");
    vm.gc.collect();
    assert(!vm.gc.owns(unit));
    assert(vm.gc.owns(escaped.as_object()));
    assert(vm.current_thread()->stack.at(chunk).as_string_view() ==
           "a long literal returned after its compiled unit is collected");
}

static void test_while_break_and_continue() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/while_break_continue.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "5",
        "8",
    };
    assert(output.lines() == expected);
}

static void test_nested_while() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/nested_while.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "3",
        "23",
    };
    assert(output.lines() == expected);
}

static void test_for_iterators() {
    VM vm;
    register_array(vm);
    native_iterator_value = 0;
    vm.define_global("native_iterator", vm.make_c_function(native_iterator));
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/for_iterators.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "1",
        "10",
        "2",
        "20",
        "3",
        "30",
        "1",
        "2",
        "null",
        "9",
        "1",
        "10",
        "100",
        "null",
        "8",
        "1",
        "10",
        "2",
        "20",
        "3",
        "30",
        "4",
        "5",
        "6",
        "1",
        "array-first",
        "null",
        "array-last",
        "4",
        "null",
        "2",
    };
    assert(output.lines() == expected);
}

static void test_range() {
    VM vm;
    assert(vm.find_global(RANGE_GLOBAL_NAME) == nullptr);
    register_standard_library(vm);
    const Value* range = vm.find_global(RANGE_GLOBAL_NAME);
    assert(range != nullptr && range->is_c_function());
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/range.al"));
    assert(dofile(vm, "compiler/range_errors.al"));
    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "[0, 1, 2, 3, 4]",
        "[2, 3, 4]",
        "[-3, -1, 1, 3]",
        "[5, 3, 1]",
        "[]",
        "[]",
        "[]",
        "[]",
        "[]",
        "[0]",
        "[4]",
        "[9007199254740992, 9007199254740993, 9007199254740994]",
        "true",
        "0",
        "[1, 2]",
        "[]",
        "0",
        "true",
        "0",
        "0",
        "1",
        "1",
        "4",
        "6",
        "1",
        "3",
        "0",
        "2",
        "[9, 0, 1, 2]",
        "range errors ok",
    };
    assert(output.lines() == expected);

    VM no_capture_vm;
    register_range(no_capture_vm);
    Compiler compiler(no_capture_vm);
    const int chunk = loadfile(compiler, "compiler/range_no_capture.al");
    const CompiledUnit& unit = compiled_unit(no_capture_vm, chunk);
    for (const RuntimeFunctionPrototype& prototype : copied(unit.function_prototypes, unit.function_prototype_count)) {
        for (const Instruction instruction : copied(prototype.code, prototype.code_size)) {
            assert(GET_OP(instruction) != Op::CloseUpvalues);
        }
    }
    assert(no_capture_vm.call(chunk));
    assert(no_capture_vm.current_thread()->stack.at(chunk).as_int() == 5);
}

static void test_native_range_and_gc() {
    VM vm;
    vm.gc.collect();
    const std::size_t permanent_objects = vm.gc.object_count();
    const auto check = [&vm, permanent_objects](Value iterator, std::initializer_list<std::int64_t> expected) {
        {
            auto root = vm.gc.root(iterator);
            Stack& stack = vm.current_thread()->stack;
            const int slot = stack.size();
            for (const std::int64_t value : expected) {
                vm.gc.collect();
                stack.push(iterator);
                assert(vm.call(slot));
                assert(stack.size() == slot + 1);
                assert(stack.at(slot).is_int() && stack.at(slot).as_int() == value);
                stack.truncate(slot);
            }
            for (int repeat = 0; repeat < 2; ++repeat) {
                vm.gc.collect();
                stack.push(iterator);
                assert(vm.call(slot));
                assert(stack.size() == slot);
            }
        }
        vm.gc.collect();
        assert(vm.gc.object_count() == permanent_objects);
    };

    constexpr std::int64_t minimum = std::numeric_limits<std::int64_t>::min();
    constexpr std::int64_t maximum = std::numeric_limits<std::int64_t>::max();
    vm.gc.set_next_collection(0);
    check(make_range(vm, 3), {0, 1, 2});
    check(make_range(vm, 0), {});
    check(make_range(vm, 3, 3, -1), {});
    check(make_range(vm, 3, 0, 1), {});
    check(make_range(vm, 0, 3, -1), {});
    check(make_range(vm, maximum - 2, maximum), {maximum - 2, maximum - 1});
    check(make_range(vm, maximum - 1, maximum, 2), {maximum - 1});
    check(make_range(vm, minimum + 2, minimum, -1), {minimum + 2, minimum + 1});
    check(make_range(vm, minimum + 1, minimum, -2), {minimum + 1});
    check(make_range(vm, minimum, maximum, maximum), {minimum, -1, maximum - 1});
    check(make_range(vm, maximum, minimum, minimum), {maximum, -1});
    check(make_range(vm, 0, minimum, minimum), {0});
    check(make_range(vm, 0, maximum, maximum), {0});

    bool rejected = false;
    try {
        (void)make_range(vm, 0, 0, 0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);
    assert(vm.current_thread()->error.empty());
}

static void test_for_closures() {
    VM vm;
    register_range(vm);
    register_array(vm);
    vm.define_global("test_gc", vm.make_c_function([](VM& target) {
        target.gc.collect();
        target.gc.set_next_collection(0);
        return 0;
    }));
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/for_closures.al"));
    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "[0, 1, 2, 3]",
        "[10, 1, 2]",
        "[10, 1, 12, 13]",
        "[0, 1, 2]",
        "[0, 1, 10, 11]",
        "[0, 1, 2]",
        "9",
        "[3, 3, 3]",
        "[first captured heap string, null, last captured heap string]",
        "[1:null:1:null, null:captured second value:null:captured second value, 3:null:3:null]",
        "[0]",
        "[10, 1]",
        "[10, 11]",
        "true",
    };
    assert(output.lines() == expected);
}

static void test_function_definition_and_call() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int add_slot = loadfile(compiler, "compiler/function_definition_call.al");
    assert(vm.call(add_slot));

    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.local(add_slot).is_function());
    const ClosureObject* add = vm.current_thread()->stack.local(add_slot).as_closure();
    const std::uint64_t add_entry = add->entry;
    assert(add->unit != nullptr);
    assert(add->function < add->unit->function_prototype_count);
    assert(add_entry < add->unit->function_prototypes[add->function].code_size);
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
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/flexible_function_arguments.al"));

    assert(vm.current_thread()->error.empty());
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
        "",
        "first\tignored",
    };
    assert(output.lines() == expected);
}

static void test_variadic_functions_and_forwarding() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/variadic_functions.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "1", "2", "null",        // declaration captures ... and pads the missing value
        "3", "4",                // assignment captures ... and ignores the extra value
        "6", "7", "null",        // forwarding to an ordinary function pads missing arguments
        "8", "9", "10",          // forwarding to an ordinary function hides extra arguments
        "12", "13",              // anonymous variadic functions share the same ABI
        "tag", "14", "15", "16", // fixed return values precede the stack-backed varargs
        "tag",                   // one-result adjustment keeps only the first fixed result
    };
    assert(output.lines() == expected);
}

static void test_variadic_prefix() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/variadic_prefix.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "1\t2\t3\t4",
                                  "5\t6\t7\t8",
                                  "9\tnull",
                                  "null\tnull",
                                  "10\t11\t12\t13",
                                  "15\tnull\tnull\tnull",
                                  "0",
                                  "26\t27",
                                  "[16, 17, 18]",
                                  "[19, 20, 21]",
                                  "method\trelay\t22\t23",
                                  "empty\trelay",
                              }));
}

static void test_return_call_results() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/return_call_results.al"));
    assert(vm.current_thread()->error.empty());
    assert(output.lines() == std::vector<std::string>(10, "true"));

    const int zero_result = vm.loadstring("fun empty() { return }\nreturn empty()");
    assert(vm.call(zero_result));
    assert(vm.current_thread()->stack.size() == zero_result);
}

static void test_call_argument_expansion() {
    VM vm;
    register_array(vm);
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/call_argument_expansion.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "10\t20\t30",
                                  "10",
                                  "1\t10\t20\t30",
                                  "10\t7",
                                  "",
                                  "null",
                                  "10\t20",
                                  "null\tnull",
                                  "5\t10",
                                  "[10, 20, 30]",
                                  "10\t20",
                                  "10\t20",
                                  "10\t20",
                                  "10\t20\t30",
                                  "1\t2",
                                  "99",
                              }));
}

static void test_variadic_c_functions_and_methods() {
    VM vm;
    register_array(vm);
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/variadic_c_functions.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "4", "prefix", "3",              // array.create CFunction receives prefix plus every expanded value
        "4", "object of Collector", "6", // ... starts with the method receiver
        "3", "object of Collector", "7", // explicit forwarding adds one receiver exactly once
        "9", "10",                       // a nested call does not replace the caller's ...
        "2", "9", "10",
        "bcd", // native Class methods also accept expanded ...
    };
    assert(output.lines() == expected);
}

static void test_recursive_function() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/recursive_function.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "120",
    };
    assert(output.lines() == expected);
}

static void test_call_depth_limit() {
    VM vm;
    assert(vm.call_depth_limit() == 1024);
    bool rejected = false;
    try {
        vm.set_call_depth_limit(0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);
    vm.set_call_depth_limit(4);

    const std::string source = R"(fun descend(n) {
    if (n == 0) {
        return 1
    }
    return descend(n - 1)
}
return descend(2)
)";
    const int allowed = vm.loadstring(source, "call_depth.al");
    assert(vm.call(allowed)); // chunk + three descend frames = four frames.
    assert(vm.current_thread()->stack.at(allowed).as_int() == 1);
    vm.current_thread()->stack.truncate(0);

    const int denied = vm.loadstring(source.substr(0, source.find("return descend(2)")) + "return descend(3)\n",
        "call_depth.al");
    assert(!vm.call(denied));
    assert(vm.current_thread()->error.message() == "call stack overflow (limit 4)");
    assert(vm.current_thread()->error.trace_text().find("call_depth.al:5: in function 'descend'") !=
           std::string::npos);
    assert(vm.current_thread()->call_stack.empty());
    assert(vm.current_thread()->stack.fp == 0);

    vm.current_thread()->clear_error();
    vm.set_call_depth_limit(5);
    assert(vm.call(denied));
    assert(vm.current_thread()->stack.at(denied).as_int() == 1);
    vm.current_thread()->stack.truncate(0);

    vm.set_call_depth_limit(1);
    const int native = vm.loadstring("return type(1)");
    assert(!vm.call(native));
    assert(vm.current_thread()->error.message() == "call stack overflow (limit 1)");
    assert(vm.current_thread()->call_stack.empty());

    VM protected_vm;
    protected_vm.set_call_depth_limit(3);
    const int protected_chunk = protected_vm.loadstring(R"(fun recurse() {
    return recurse()
}
var result = call(recurse)
return result is error, result.message
)");
    assert(protected_vm.call(protected_chunk));
    assert(protected_vm.current_thread()->stack.at(protected_chunk).as_bool());
    assert(protected_vm.current_thread()->stack.at(protected_chunk + 1).as_string_view() ==
           "call stack overflow (limit 3)");

    VM worker_vm;
    worker_vm.set_call_depth_limit(2);
    const int worker_chunk = worker_vm.loadstring(R"(fun recurse() {
    return recurse()
}
return recurse()
)");
    Thread* worker = worker_vm.create_thread(worker_vm.current_thread()->stack.at(worker_chunk));
    int result_count = 0;
    assert(!worker_vm.run(worker, result_count));
    assert(worker->state == ThreadState::Dead);
    assert(worker->error.message() == "call stack overflow (limit 2)");
    assert(worker->call_stack.empty());
    assert(worker_vm.current_thread()->error.empty());
}

static void test_function_implicit_return_and_call_statement() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/implicit_return.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "called",
        "returned",
        "",
    };
    assert(output.lines() == expected);
}

static void test_call_and_return_result_adjustment() {
    VM vm;
    Compiler compiler(vm);
    const int chunk = compiler.compile(Parser(R"(
fun none() { return }
fun one() { return 7 }
fun pair() { return 8, 9 }
fun forward_value(...) { return one(...) }
fun forward_member(...) {
    var object = ...
    return object.invoke(...)
}
one()
var a = none()
var b = one()
var c = pair()
var d, e = one()
return a, b, c, d, e
)")
            .parse_program());

    bool found_value_call = false;
    bool found_value_vararg = false;
    bool found_member_vararg = false;
    bool found_zero_result_call = false;
    bool found_one_result_call = false;
    bool found_multiple_result_call = false;
    bool found_zero_return = false;
    bool found_one_return = false;
    bool found_forwarded_return = false;
    const CompiledUnit& unit = compiled_unit(vm, chunk);
    for (const RuntimeFunctionPrototype& prototype : copied(unit.function_prototypes, unit.function_prototype_count)) {
        for (std::size_t i = 0; i < prototype.code_size; ++i) {
            const Op op = GET_OP(prototype.code[i]);
            if (op == Op::CallValue || op == Op::CallValueVararg || op == Op::CallMember ||
                op == Op::CallMemberVararg) {
                found_value_call = found_value_call || op == Op::CallValue;
                found_value_vararg = found_value_vararg || op == Op::CallValueVararg;
                found_member_vararg = found_member_vararg || op == Op::CallMemberVararg;
                if (op == Op::CallMemberVararg) {
                    assert(GET_K(prototype.code[i]));
                    assert(prototype.constants[GET_B(prototype.code[i])].as_string_view() == "invoke");
                }
                assert(i + 1 < prototype.code_size);
                if (GET_OP(prototype.code[i + 1]) == Op::ReturnCall) {
                    found_forwarded_return = true;
                    assert(GET_A(prototype.code[i]) ==
                        GET_A(prototype.code[i + 1]) + GET_B(prototype.code[i + 1]));
                    continue;
                }
                assert(GET_OP(prototype.code[i + 1]) == Op::AdjustResults);
                assert(GET_A(prototype.code[i]) == GET_A(prototype.code[i + 1]));
                const int result_count = GET_B(prototype.code[i + 1]);
                found_zero_result_call = found_zero_result_call || result_count == 0;
                found_one_result_call = found_one_result_call || result_count == 1;
                found_multiple_result_call = found_multiple_result_call || result_count > 1;
            }
            if (op == Op::ReturnValue) {
                found_zero_return = found_zero_return || GET_B(prototype.code[i]) == 0;
                found_one_return = found_one_return || GET_B(prototype.code[i]) == 1;
            }
        }
    }
    assert(found_value_call);
    assert(found_value_vararg);
    assert(found_member_vararg);
    assert(found_zero_result_call);
    assert(found_one_result_call);
    assert(found_multiple_result_call);
    assert(found_zero_return);
    assert(found_one_return);
    assert(found_forwarded_return);

    assert(vm.call(chunk));
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.at(chunk).is_null());
    assert(vm.current_thread()->stack.at(chunk + 1).as_int() == 7);
    assert(vm.current_thread()->stack.at(chunk + 2).as_int() == 8);
    assert(vm.current_thread()->stack.at(chunk + 3).as_int() == 7);
    assert(vm.current_thread()->stack.at(chunk + 4).is_null());
}

static void test_anonymous_functions() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/anonymous_functions.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "42",
        "15",
        "120",
        "9",
        "42",
        "42",
        "42",
        "42",
        "11",
        "42",
        "7",
        "8",
    };
    assert(output.lines() == expected);
}

static void test_arrow_function_shorthand() {
    VM vm;
    assert(dofile(vm, "compiler/arrow_function_shorthand.al"));
    assert(vm.current_thread()->error.empty());
}

static void test_multiple_assignment_and_returns() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/multiple_assignment.al"));

    assert(vm.current_thread()->error.empty());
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

static void test_compound_assignment() {
    VM vm;
    register_standard_library(vm);
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/compound_assignment.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "24", "3", "3.5", "3", "1", "5", "5", "8", "12", "21", "true", "21", "7",
                                  "4", "12", "1", "1", "1", "7", "90", "7", "90", "7", "9", "7",
                              }));

    Compiler compiler(vm);
    for (const auto& [source, message] : {
             std::pair<std::string_view, std::string_view>{"missing += 1", "undefined variable 'missing'"},
             {"print += 1", "cannot assign to global 'print'"},
             {"print ??= 1", "cannot assign to global 'print'"},
         }) {
        bool rejected = false;
        try {
            (void)compiler.compile(*Parser(source).parse_statement());
        } catch (const CompileError& error) {
            rejected = std::string_view(error.what()).find(message) != std::string_view::npos;
        }
        assert(rejected);
    }
}

static void test_null_coalescing_assignment() {
    VM vm;
    assert(dofile(vm, "compiler/null_coalescing_assignment.al"));
    assert(vm.current_thread()->error.empty());
}

static void test_multiple_variable_declaration() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/multiple_variable_declaration.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "10", "20",         // matching declaration and expanded call
        "10", "20", "null", // missing value is padded
        "1", "2", "1",      // extra value is ignored after its side effect
        "null", "null",     // all declared names start as null before RHS evaluation
    };
    assert(output.lines() == expected);
}

static void test_lua_style_closures_and_multilevel_upvalues() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int first_counter_slot = loadfile(compiler, "compiler/closures.al");
    assert(vm.call(first_counter_slot));
    const int second_counter_slot = first_counter_slot + 1;
    const int shared_slot = first_counter_slot + 2;
    const int l4_slot = first_counter_slot + 3;
    const int get_slot = first_counter_slot + 4;

    assert(vm.current_thread()->error.empty());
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

    ClosureObject* first_counter = vm.current_thread()->stack.at(first_counter_slot).as_closure();
    ClosureObject* second_counter = vm.current_thread()->stack.at(second_counter_slot).as_closure();
    assert(first_counter->upvalue_count == 1);
    assert(second_counter->upvalue_count == 1);
    assert(!first_counter->upvalues[0]->is_open());
    assert(!second_counter->upvalues[0]->is_open());
    assert(first_counter->upvalues[0] != second_counter->upvalues[0]);

    ClosureObject* shared = vm.current_thread()->stack.at(shared_slot).as_closure();
    assert(shared->upvalue_count == 2);
    ClosureObject* increment = shared->upvalues[0]->closed.as_closure();
    ClosureObject* read = shared->upvalues[1]->closed.as_closure();
    assert(increment->upvalues[0] == read->upvalues[0]);
    assert(!increment->upvalues[0]->is_open());

    ClosureObject* l4 = vm.current_thread()->stack.at(l4_slot).as_closure();
    assert(l4->upvalue_count == 3);
    for (std::size_t i = 0; i < l4->upvalue_count; ++i) {
        assert(!l4->upvalues[i]->is_open());
    }

    ClosureObject* get = vm.current_thread()->stack.at(get_slot).as_closure();
    assert(!get->upvalues[0]->is_open());
    assert(get->upvalues[0]->closed.is_int());
    assert(get->upvalues[0]->closed.as_int() == 42);
}

static void test_string_members() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/string_members.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "5", "ell", "lo", "ell", "hello", "", "", "", "",
        "hello", // sub 返回新字符串，不修改接收者
        "15", "2345678901234", "5", "123456789012345", "3", "234",
        "123456789012345", // upvalue 也保持不变
    };
    assert(output.lines() == expected);
}

static void test_string_library() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/string_library.al"));

    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> expected = {
        "",
        "hello world",
        "a-b-c",
        "",
        "script/iterator",
        "script:iterator",
        "1 + 2 = 3",
        "{right} left",
        "null",
        "true",
        "42",
        "same",
        "2",
        "4",
        "null",
        "4",
        "2",
        "4",
        "baXX",
        "baXna",
        "-a-b",
        "true",
        "false",
        "true",
        "false",
        "[one, two, three]",
        "[a, , b, ]",
        "direct",
        "iteration",
        "abc xyz",
        "ABC XYZ",
        "trimmed",
        "43",
        "-9223",
        "12.5",
        "null",
        "null",
    };
    assert(output.lines() == expected);
}

static void test_class_and_object_runtime() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int class_slot = loadfile(compiler, "compiler/class_object.al");
    const int first_slot = class_slot + 1;
    const int second_slot = class_slot + 2;

    std::size_t member_call_count = 0;
    const CompiledUnit& unit = compiled_unit(vm, class_slot);
    for (const RuntimeFunctionPrototype& prototype : copied(unit.function_prototypes, unit.function_prototype_count)) {
        for (std::size_t i = 0; i < prototype.code_size; ++i) {
            const Instruction instruction = prototype.code[i];
            if (GET_OP(instruction) != Op::CallMember && GET_OP(instruction) != Op::CallMemberVararg)
                continue;
            ++member_call_count;
            assert(GET_K(instruction));
            assert(static_cast<std::size_t>(GET_B(instruction)) < prototype.constant_count);
            assert(prototype.constants[GET_B(instruction)].is_string());
        }
    }
    assert(member_call_count != 0);

    const bool called = vm.call(class_slot);
    assert(called);

    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.at(class_slot).is_class());
    assert(vm.current_thread()->stack.at(first_slot).is_instance());
    assert(vm.current_thread()->stack.at(second_slot).is_instance());
    assert(vm.current_thread()->stack.at(first_slot).as_instance() !=
           vm.current_thread()->stack.at(second_slot).as_instance());
    assert(vm.current_thread()->stack.at(first_slot).as_instance()->class_value ==
           vm.current_thread()->stack.at(class_slot).as_class());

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

static void test_member_call_argument_encoding() {
    VM vm;
    Compiler compiler(vm);
    const int chunk = compiler.compile(Parser(R"(
class Item {
    fun use(self, first, second) {}
}
var item = new Item
item.use()
item.use(1)
item.use(1, 2)
)")
            .parse_program());
    const RuntimeFunctionPrototype& prototype = compiled_unit(vm, chunk).function_prototypes[0];

    std::vector<int> argument_counts;
    for (std::size_t i = 0; i < prototype.code_size; ++i) {
        const Instruction instruction = prototype.code[i];
        if (GET_OP(instruction) != Op::CallMember) {
            continue;
        }
        argument_counts.push_back(GET_C(instruction));
        assert(GET_K(instruction));
        assert(prototype.constants[GET_B(instruction)].as_string_view() == "use");
    }
    assert((argument_counts == std::vector<int>{0, 1, 2}));

    const std::size_t use_constants =
        static_cast<std::size_t>(std::count_if(prototype.constants, prototype.constants + prototype.constant_count,
            [](const Value& value) { return value.is_string() && value.as_string_view() == "use"; }));
    assert(use_constants == 1);
}

static void test_member_call_large_constant_pool() {
    VM vm;
    Compiler compiler(vm);
    std::string source = "var obj = {}\nvar ignored = null\n";
    for (int i = 0; i < 260; ++i) {
        source += "ignored = 'constant_" + std::to_string(i) + "'\n";
    }
    source += "obj.use = fun() { return 7 }\nreturn obj.use()\n";
    const int chunk = compiler.compile(Parser(source).parse_program());
    const RuntimeFunctionPrototype& prototype = compiled_unit(vm, chunk).function_prototypes[0];
    const auto call = std::find_if(prototype.code, prototype.code + prototype.code_size,
        [](Instruction instruction) { return GET_OP(instruction) == Op::CallMember; });
    assert(call != prototype.code + prototype.code_size);
    assert(!GET_K(*call));
    assert(call != prototype.code);
    const Instruction load_name = *(call - 1);
    assert(GET_OP(load_name) == Op::LoadConst);
    assert(GET_A(load_name) == GET_B(*call));
    assert(GET_Bx(load_name) > MASK_B);
    assert(prototype.constants[GET_Bx(load_name)].as_string_view() == "use");
    assert(vm.call(chunk));
    assert(vm.current_thread()->stack.at(chunk).as_int() == 7);
}

static void test_class_inheritance() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int result_slot = loadfile(compiler, "compiler/class_inheritance.al");
    assert(vm.call(result_slot));
    assert(vm.current_thread()->error.empty());

    ClassObject* base = vm.current_thread()->stack.at(result_slot).as_class();
    ClassObject* middle = vm.current_thread()->stack.at(result_slot + 1).as_class();
    ClassObject* child = vm.current_thread()->stack.at(result_slot + 2).as_class();
    ObjectInstance* instance = vm.current_thread()->stack.at(result_slot + 3).as_instance();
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

static void test_call_metamethod() {
    VM vm;
    vm.define_global("native_callable", vm.make_c_function(native_method_echo, 2));
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/call_metamethod.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "base:value",
                                  "object:override",
                                  "var:a",
                                  "b",
                                  "var:c",
                                  "d",
                                  "native",
                              }));
}

static void test_member_metamethods() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/member_metamethods.al"));
    assert(vm.current_thread()->error.empty());

    const std::vector<std::string> expected = {
        "10",   // Missing member resolved by the Class __get function.
        "20",   // Object __get takes priority over the Class __get function.
        "null", // An existing null field does not invoke __get.
        "7",    // A declared method takes priority over __get.
        "42",   // Missing assignment invokes the Class __set function.
        "42",   // Object __set takes priority over the Class __set function.
        "8",    // An assignment to a declared method name shadows the method.
        "9",    // A function returned by __get remains a callback, without an injected receiver.
    };
    assert(output.lines() == expected);
}

static void test_plain_objects() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int result_slot = loadfile(compiler, "compiler/plain_object.al");
    assert(vm.call(result_slot));
    assert(vm.current_thread()->error.empty());

    const Value& first = vm.current_thread()->stack.at(result_slot);
    const Value& second = vm.current_thread()->stack.at(result_slot + 1);
    assert(first.is_plain_object());
    assert(second.is_plain_object());
    assert(first.as_plain_object() != second.as_plain_object());
    assert(first.as_plain_object()->find_field("value")->as_int() == 40);
    assert(vm.type_of(first) == vm.object_class);

    assert((output.lines() == std::vector<std::string>{
                                  "40",
                                  "null",
                                  "42",
                                  "true",
                                  "false",
                                  "true",
                                  "true",
                                  "missing:unknown",
                                  "42",
                                  "42",
                                  "43",
                              }));
}

static void test_object_literals_and_value_keys() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int result_slot = loadfile(compiler, "compiler/object_literals.al");
    assert(vm.call(result_slot));
    assert(vm.current_thread()->error.empty());

    const Value& object_value = vm.current_thread()->stack.at(result_slot);
    const Value& identity = vm.current_thread()->stack.at(result_slot + 1);
    assert(object_value.is_plain_object());
    assert(identity.is_plain_object());
    const PlainObject* object = object_value.as_plain_object();
    assert(object->fields.size() == 6);
    assert(object->find_field("a")->as_string_view() == "overwritten");
    assert(object->find_field("b")->as_string_view() == "quoted");
    assert(object->find_field(Value(static_cast<std::int64_t>(42)))->as_string_view() == "integer");
    assert(object->find_field(Value(42.0))->as_string_view() == "float");
    assert(object->find_field(Value(true))->as_string_view() == "boolean");
    assert(object->find_field(identity)->as_string_view() == "identity");
    assert((output.lines() == std::vector<std::string>{"overwritten", "quoted", "old", "7"}));
}

static void test_weak_field_api() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int result_slot = loadfile(compiler, "compiler/weak_fields.al");
    assert(vm.call(result_slot));
    assert(vm.current_thread()->error.empty());
    const Stack& stack = vm.current_thread()->stack;
    assert(stack.at(result_slot).as_plain_object()->has_weak_keys());
    assert(!stack.at(result_slot).as_plain_object()->has_weak_values());
    assert(!stack.at(result_slot + 1).as_instance()->has_weak_keys());
    assert(stack.at(result_slot + 1).as_instance()->has_weak_values());
    assert(!stack.at(result_slot + 2).as_class()->has_weak_keys());
    assert(!stack.at(result_slot + 2).as_class()->has_weak_values());
    assert((output.lines() == std::vector<std::string>{"true\tfalse", "42", "false\ttrue", "true", "false\tfalse",
                                 "true", "true", "true", "true", "true"}));
}

static void test_array_literals() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int result_slot = loadfile(compiler, "compiler/array_literals.al");
    assert(vm.call(result_slot));
    assert(vm.current_thread()->error.empty());

    const Value& values_value = vm.current_thread()->stack.at(result_slot);
    const Value& empty_value = vm.current_thread()->stack.at(result_slot + 1);
    const ArrayObject* values = as_array(values_value);
    const ArrayObject* empty = as_array(empty_value);
    assert(values != nullptr && empty != nullptr);
    assert(values->elements.size() == 4);
    assert(values->at(0).as_int() == 1);
    assert(values->at(1).as_int() == 25);
    assert(as_array(values->at(2)) != nullptr);
    assert(values->at(3).is_plain_object());
    assert(values->find_field("0") == nullptr);
    assert(empty->elements.size() == 1 && empty->at(0).as_string_view() == "first");
    assert((output.lines() == std::vector<std::string>{
                                  "1", "20", "4", "item", "2", "true", "3", "25", "false", "first", "8", "9"}));
}

static void test_object_index_access() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/object_index.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "integer",
                                  "second",
                                  "third",
                                  "boolean",
                                  "identity",
                                  "42",
                                  "instance",
                                  "dot",
                                  "base static",
                                  "5",
                                  "13",
                                  "original receiver",
                                  "original key",
                              }));
}

static void test_freeze_and_unfreeze() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int result_slot = loadfile(compiler, "compiler/freeze.al");
    assert(vm.call(result_slot));
    assert(vm.current_thread()->error.empty());

    const Value& result = vm.current_thread()->stack.at(result_slot);
    assert(result.is_plain_object());
    assert(result.as_plain_object()->frozen);
    assert(result.as_plain_object()->find_field("name")->as_string_view() == "result");
    assert((output.lines() == std::vector<std::string>{"true", "true", "2", "3", "true", "true", "42"}));
}

static void test_missing_member_reads() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/missing_member_reads.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "plain\tnull\tnull\tfalse", "present\ttrue\tnull",
                                  "frozen\ttrue\ttrue\tnull", "unfrozen\tnull", "class\t9\tnull",
                                  "instance\tnull\tnull", "strict-instance\ttrue", "strict-class\ttrue",
                                  "getter\t13", "coalesce\t5", "coalesce-value\t7",
                              }));
}

static void test_binary_metamethods_and_stable_array_sort() {
    VM vm;
    register_array(vm);
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/binary_metamethods.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "false",
                                  "true",
                                  "false",
                                  "true",
                                  "true",
                                  "false",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "false",
                                  "1",
                                  "2",
                                  "3",
                                  "lower",
                                  "first-two",
                                  "second-two",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                              }));
}

static void test_arithmetic_metamethods() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/arithmetic_metamethods.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "26",
                                  "19",
                                  "14",
                                  "11",
                                  "60",
                                  "45",
                                  "10",
                                  "7",
                                  "3",
                                  "2",
                                  "2",
                                  "3",
                                  "12",
                              }));
}

static void test_bitwise_and_unary_metamethods() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/bitwise_unary_metamethods.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "8",
                                  "14",
                                  "6",
                                  "48",
                                  "3",
                                  "12",
                                  "-12",
                                  "-13",
                                  "false",
                                  "true",
                              }));
}

static void assert_function_runtime_error(std::string_view filename, const std::string& expected_error) {
    VM vm;
    assert(!dofile(vm, filename));
    assert(vm.current_thread()->error.trace_text().find(expected_error) != std::string::npos);
}

static void assert_array_runtime_error(std::string_view filename, const std::string& expected_error) {
    VM vm;
    register_array(vm);
    assert(!dofile(vm, filename));
    assert(vm.current_thread()->error.trace_text().find(expected_error) != std::string::npos);
}

static void assert_bytes_runtime_error(std::string_view filename, const std::string& expected_error) {
    VM vm;
    register_bytes(vm);
    assert(!dofile(vm, filename));
    assert(vm.current_thread()->error.trace_text().find(expected_error) != std::string::npos);
}

static void test_multiple_compile_chunks() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);

    const int first_slot = loadfile(compiler, "compiler/chunks_first.al");
    ClosureObject* first_closure = vm.current_thread()->stack.at(first_slot).as_closure();
    const int second_slot = loadfile(compiler, "compiler/chunks_second.al");
    ClosureObject* second_closure = vm.current_thread()->stack.at(second_slot).as_closure();

    assert(first_slot == 0);
    assert(second_slot == 1);
    assert(first_closure->unit != second_closure->unit);
    assert(first_closure->entry == 0);
    assert(second_closure->entry == 0);
    // first 并不在栈顶；调用它时，后面的 second closure 必须保留。
    const bool called_first = vm.call(first_slot);
    assert(called_first);
    assert(vm.current_thread()->stack.size() == 1);
    assert(vm.current_thread()->stack.at(first_slot).is_function());
    assert(vm.current_thread()->stack.at(first_slot).as_closure() == second_closure);
    const bool called_second = vm.call(first_slot);
    assert(called_second);
    assert(vm.current_thread()->stack.size() == 0);
    assert((output.lines() == std::vector<std::string>{
                                  "first",
                                  "second",
                              }));

    const std::size_t object_count = vm.gc.object_count();
    bool failed = false;
    try {
        loadfile(compiler, "compiler/chunks_invalid.al");
    } catch (const CompileError&) {
        failed = true;
    }
    assert(failed);
    vm.gc.collect();
    assert(vm.gc.object_count() <= object_count);
    assert(vm.current_thread()->stack.size() == 0);

    const int result_slot = loadfile(compiler, "compiler/chunks_return.al");
    assert(vm.current_thread()->stack.at(result_slot).is_function());
    const bool called_returning = vm.call(result_slot);
    assert(called_returning);
    assert(vm.current_thread()->stack.size() == result_slot + 1);
    assert(vm.current_thread()->stack.at(result_slot).is_int());
    assert(vm.current_thread()->stack.at(result_slot).as_int() == 42);
}

static void test_vm_globals() {
    VM vm;
    StdoutCapture output(vm);
    const Value* initial_version = vm.find_global(VERSION_GLOBAL_NAME);
    assert(initial_version != nullptr);
    assert(initial_version->is_string());
    const std::string expected_version(initial_version->as_string_view());
    assert(expected_version.find("alang 0.1.0 (") == 0);
    assert(expected_version.find("] on ") != std::string::npos);

    Compiler compiler(vm);
    const int chunk_slot = loadfile(compiler, "compiler/globals.al");

    bool has_get_global = false;
    const RuntimeFunctionPrototype& prototype = compiled_unit(vm, chunk_slot).function_prototypes[0];
    for (const Instruction instruction : copied(prototype.code, prototype.code_size)) {
        has_get_global = has_get_global || GET_OP(instruction) == Op::GetGlobalConst;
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
        loadfile(compiler, "compiler/compile_errors/assign_global.al");
    } catch (const CompileError& error) {
        assignment_failed =
            std::string(error.what()).find("cannot assign to global '__version__'") != std::string::npos;
    }
    assert(assignment_failed);
    const Value* unchanged_version = vm.find_global(VERSION_GLOBAL_NAME);
    assert(unchanged_version != nullptr);
    assert(unchanged_version->as_string_view() == expected_version);
}

static void test_builtin_print() {
    VM vm;
    StdoutCapture output(vm);
    const Value* print = vm.find_global(PRINT_GLOBAL_NAME);
    assert(print != nullptr);
    assert(print->type == ValueType::CFunction);
    assert(print->is_c_function());
    assert(print->as_c_function() == builtin_print);
    assert(print->as_closure()->arity == 0);
    const std::string print_name = print_text(*print);
    assert(print_name.rfind("cfunction@0x", 0) == 0);
    assert(value_text(*print) == "type=cfunction " + print_name);

    assert(dofile(vm, "compiler/builtin_print.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "hello from alang",
                                  "null",
                                  print_name,
                              }));
}

static void test_builtin_array() {
    VM vm;
    StdoutCapture output(vm);
    assert(vm.find_global(ARRAY_GLOBAL_NAME) != nullptr);
    register_standard_library(vm);
    const Value* array_class = vm.find_global(ARRAY_GLOBAL_NAME);
    assert(array_class != nullptr);
    assert(array_class->is_class());
    assert(!array_class->as_class()->newable);
    assert(array_class->as_class()->find_field("create") != nullptr);
    assert(array_class->as_class()->find_field(ITER_METAMETHOD_NAME) != nullptr);
    assert(array_class->as_class()->find_method("resize") != nullptr);
    assert(array_class->as_class()->find_method("to_string") != nullptr);
    assert(array_class->as_class()->find_method("sort") != nullptr);
    assert(array_class->as_class()->find_method("sort_by") != nullptr);
    assert(array_class->as_class()->find_field("from") != nullptr);
    assert(array_class->as_class()->find_method("extend") != nullptr);
    assert(array_class->as_class()->find_method("pop") != nullptr);
    assert(array_class->as_class()->find_method("find") != nullptr);
    assert(array_class->as_class()->find_method("find_if") != nullptr);
    assert(array_class->as_class()->find_method("insert") != nullptr);
    assert(array_class->as_class()->find_method("remove_at") != nullptr);
    assert(array_class->as_class()->find_method("remove_if") != nullptr);
    assert(array_class->as_class()->find_method("unpack") != nullptr);

    assert(dofile(vm, "compiler/builtin_array.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "object of array",
                                  "[]",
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
                                  "[1, text, null]",
                              }));
}

static void test_array_unpack() {
    VM vm;
    register_standard_library(vm);
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/array_unpack.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "[1, null, 3]",
                                  "[prefix, 1, null, 3]",
                                  "[1, suffix]",
                                  "[1]",
                                  "0",
                                  "1\tnull\t3\tnull",
                                  "1\tnull\t3",
                                  "300",
                                  "299",
                                  "300",
                                  "299\t0",
                                  "300",
                                  "[9, 1, null, 3]",
                                  "300",
                                  "true",
                              }));
}

static void test_builtin_array_methods() {
    VM vm;
    StdoutCapture output(vm);
    register_array(vm);

    assert(dofile(vm, "compiler/array_methods.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "[1, 2, 3]",
                                  "[1, null, 3]",
                                  "[a, null]",
                                  "[]",
                                  "[1, 2]",
                                  "[7]",
                                  "true",
                                  "[10, 20]",
                                  "[2, 3, 4]",
                                  "[1, 2, 3, 4]",
                                  "[1, 2, 3, 4, 1, 2, 3, 4]",
                                  "5",
                                  "[1, 2, 3, 4, 1, 2, 3, 4]",
                                  "1",
                                  "null",
                                  "3",
                                  "[0, 1, 2, 3, 4, 99, 1, 2, 3, 4, 100]",
                                  "99",
                                  "[0, 1, 2, 3, 4, 1, 2, 3, 4, 100]",
                                  "6",
                                  "[1, 3, 1, 3]",
                                  "0",
                                  "[4, 3, 2, 1]",
                                  "true",
                                  "false",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "false",
                                  "false",
                                  "false",
                                  "true",
                                  "[a, e, cc, dd, bbb]",
                                  "5",
                                  "[4, 3, 2, 1]",
                                  "true",
                                  "false",
                              }));
}

static void test_array_gc_backed_storage() {
    VM vm;
    register_array(vm);
    SlotBufferObject<Value>* final_buffer = nullptr;
    ArrayObject* array = nullptr;
    {
        const Value array_value = make_array(vm);
        auto array_root = vm.gc.root(array_value);
        array = as_array(array_value);
        assert(array != nullptr && array->elements.storage() == nullptr);

        const std::size_t bytes_before_buffer = vm.gc.allocated_bytes();
        const std::size_t objects_before_buffer = vm.gc.object_count();
        array->push(Value(1));
        SlotBufferObject<Value>* first_buffer = array->elements.storage();
        assert(first_buffer != nullptr && first_buffer->capacity == 4);
        assert(first_buffer->gc_size == sizeof(SlotBufferObject<Value>) + 3 * sizeof(Value));
        assert(vm.gc.allocated_bytes() == bytes_before_buffer + first_buffer->gc_size);
        assert(vm.gc.object_count() == objects_before_buffer + 1);
        assert(vm.gc.owns(first_buffer));

        vm.gc.set_next_collection(0);
        array->push(vm.make_string("a live string inside the array"));
        array->push(Value(2));
        array->push(Value(3));
        array->push(vm.make_string("a removable string inside the array"));
        final_buffer = array->elements.storage();
        assert(final_buffer != first_buffer && final_buffer->capacity == 8);
        assert(final_buffer->gc_size == sizeof(SlotBufferObject<Value>) + 7 * sizeof(Value));
        assert(!vm.gc.owns(first_buffer));
        vm.gc.collect();
        assert(array->elements[1].as_string_view() == "a live string inside the array");
        assert(array->elements[4].as_string_view() == "a removable string inside the array");

        Object* removed = array->elements[4].as_object();
        array->resize(2);
        SlotBufferObject<Value>* smaller_buffer = array->elements.storage();
        assert(smaller_buffer != final_buffer && smaller_buffer->capacity == 4);
        assert(!vm.gc.owns(final_buffer));
        vm.gc.collect();
        assert(!vm.gc.owns(removed));
        Object* live = array->elements[1].as_object();
        array->clear();
        assert(array->elements.storage() == nullptr);
        assert(!vm.gc.owns(smaller_buffer));
        vm.gc.collect();
        assert(!vm.gc.owns(live));
        array->push(Value(9));
        assert(array->elements[0].as_int() == 9);

        vm.gc.set_next_collection(std::numeric_limits<std::size_t>::max());
        SlotBufferObject<Value>* unrooted_buffer = array->elements.storage();
        const std::size_t unrooted_buffer_bytes = unrooted_buffer->gc_size;
        const std::size_t bytes_before_growth = vm.gc.allocated_bytes();
        const std::size_t objects_before_growth = vm.gc.object_count();
        array->elements.reserve(8);
        assert(vm.gc.allocated_bytes() ==
               bytes_before_growth - unrooted_buffer_bytes + array->elements.storage()->gc_size);
        assert(vm.gc.object_count() == objects_before_growth);
        assert(!vm.gc.owns(unrooted_buffer));

        SlotBufferObject<Value>* rooted_buffer = array->elements.storage();
        {
            auto buffer_root = vm.gc.root(rooted_buffer);
            array->elements.reserve(16);
            assert(vm.gc.owns(rooted_buffer));
        }
        vm.gc.collect();
        assert(!vm.gc.owns(rooted_buffer));
    }
    vm.gc.collect();
    assert(!vm.gc.owns(array));
    assert(!vm.gc.owns(final_buffer));

    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/array_gc_storage.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "[a, bb, ccc]", "[a, bb, ccc]", "inserted value", "[a, bb, ccc]"}));
}

static void test_builtin_bytes() {
    VM vm;
    StdoutCapture output(vm);
    assert(vm.find_global(BYTES_GLOBAL_NAME) == nullptr);
    register_standard_library(vm);
    const Value* bytes_class = vm.find_global(BYTES_GLOBAL_NAME);
    assert(bytes_class != nullptr);
    assert(bytes_class->is_class());
    assert(!bytes_class->as_class()->newable);
    assert(bytes_class->as_class()->find_field("create") != nullptr);
    assert(bytes_class->as_class()->find_field("from_string") != nullptr);
    assert(bytes_class->as_class()->find_field("from_hex") != nullptr);
    assert(bytes_class->as_class()->find_field("little_endian")->as_int() == 0);
    assert(bytes_class->as_class()->find_field("big_endian")->as_int() == 1);
    const Value* native_endian = bytes_class->as_class()->find_field("native_endian");
    assert(native_endian != nullptr);
    assert(native_endian->as_int() == 0 || native_endian->as_int() == 1);
    assert(bytes_class->as_class()->find_method("read_i8") != nullptr);
    assert(bytes_class->as_class()->find_method("read_i64") != nullptr);
    assert(bytes_class->as_class()->find_method("read_u64") == nullptr);
    assert(bytes_class->as_class()->find_method("write_u64") == nullptr);
    assert(bytes_class->as_class()->find_method("write_f64") != nullptr);
    assert(bytes_class->as_class()->find_method("endian") != nullptr);

    assert(dofile(vm, "compiler/bytes.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "24",
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "-128",
                                  "255",
                                  "-12345",
                                  "54321",
                                  "-123456789",
                                  "4000000000",
                                  "-5000000000",
                                  "5000000000",
                                  "1.5",
                                  "-2.25",
                                  "52",
                                  "18",
                                  "18",
                                  "52",
                                  "26",
                                  "0",
                                  "3",
                                  "ABC",
                                  "65",
                                  "66",
                                  "67",
                                  "16706",
                                  "0",
                                  "3",
                                  "0",
                                  "175",
                                  "16",
                                  "44816",
                                  "255",
                                  "18",
                                  "52",
                                  "true",
                                  "true",
                                  "true",
                              }));
}

static void test_bytes_gc_backed_storage() {
    VM vm;
    register_bytes(vm);
    SlotBufferObject<std::uint8_t>* final_buffer = nullptr;
    BytesObject* bytes = nullptr;
    {
        const Value bytes_value = make_bytes(vm, 3);
        auto bytes_root = vm.gc.root(bytes_value);
        bytes = as_bytes(bytes_value);
        assert(bytes != nullptr);
        SlotBufferObject<std::uint8_t>* first_buffer = bytes->data.storage();
        assert(first_buffer != nullptr && first_buffer->capacity == 3);
        assert(first_buffer->gc_size == sizeof(SlotBufferObject<std::uint8_t>) + 2);
        assert(vm.gc.owns(first_buffer));
        assert(bytes->data[0] == 0 && bytes->data[1] == 0 && bytes->data[2] == 0);

        bytes->data[0] = 42;
        bytes->data[2] = 99;
        vm.gc.set_next_collection(0);
        bytes->data.resize(9);
        final_buffer = bytes->data.storage();
        assert(final_buffer != first_buffer && final_buffer->capacity == 9);
        assert(!vm.gc.owns(first_buffer));
        assert(bytes->data[0] == 42 && bytes->data[2] == 99);
        for (std::size_t index = 3; index < 9; ++index) {
            assert(bytes->data[index] == 0);
        }
        vm.gc.collect();
        assert(!vm.gc.owns(first_buffer));
        assert(vm.gc.owns(final_buffer));

        bytes->data.resize(1);
        SlotBufferObject<std::uint8_t>* smaller_buffer = bytes->data.storage();
        assert(smaller_buffer != final_buffer && smaller_buffer->capacity == 2);
        assert(!vm.gc.owns(final_buffer));
        bytes->data.resize(4);
        assert(!vm.gc.owns(smaller_buffer));
        assert(bytes->data[0] == 42);
        assert(bytes->data[1] == 0 && bytes->data[2] == 0 && bytes->data[3] == 0);
        SlotBufferObject<std::uint8_t>* current_buffer = bytes->data.storage();
        bytes->data.clear();
        assert(bytes->data.empty());
        assert(bytes->data.storage() == nullptr);
        assert(!vm.gc.owns(current_buffer));
    }
    vm.gc.collect();
    assert(!vm.gc.owns(bytes));
    assert(!vm.gc.owns(final_buffer));
}

static void test_builtin_io() {
    constexpr const char* io_test_path = "alang_io_test.bin";
    std::remove(io_test_path);

    VM vm;
    StdoutCapture output(vm);
    std::FILE* input = std::tmpfile();
    assert(input != nullptr);
    assert(std::fwrite("IN", 1, 2, input) == 2);
    assert(std::fseek(input, 0, SEEK_SET) == 0);
    vm.set_input(input);
    assert(vm.find_global(IO_GLOBAL_NAME) == nullptr);
    register_standard_library(vm);
    const Value* io_class = vm.find_global(IO_GLOBAL_NAME);
    assert(io_class != nullptr && io_class->is_class());
    assert(io_class->as_class()->find_field("open") != nullptr);
    assert(io_class->as_class()->find_field("file") != nullptr);
    assert(io_class->as_class()->find_field("stdin") != nullptr);
    assert(io_class->as_class()->find_field("stdout") != nullptr);
    assert(io_class->as_class()->find_field("stderr") != nullptr);
    const Value* file_type = io_class->as_class()->find_field("file");
    assert(file_type != nullptr && file_type->is_class());
    assert(file_type->as_class()->find_method("read") != nullptr);
    assert(file_type->as_class()->find_method("write") != nullptr);
    assert(file_type->as_class()->find_method("clearerr") != nullptr);
    vm.define_global("io_test_path", vm.make_string(io_test_path));

    assert(dofile(vm, "compiler/io.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "true",
                                  "true",
                                  "true",
                                  "true",
                                  "IN",
                                  "3",
                                  "3",
                                  "6",
                                  "0",
                                  "6",
                                  "65",
                                  "66",
                                  "67",
                                  "0",
                                  "255",
                                  "16",
                                  "false",
                                  "0",
                                  "true",
                                  "false",
                                  "false",
                                  "3",
                                  "0",
                                  "255",
                                  "16",
                                  "io stdout",
                              }));
    vm.set_input(stdin);
    assert(std::fclose(input) == 0);
    assert(std::remove(io_test_path) == 0);
}

static void test_io_closed_file_error() {
    constexpr const char* io_test_path = "alang_io_closed_test.bin";
    std::remove(io_test_path);

    VM vm;
    register_standard_library(vm);
    vm.define_global("io_test_path", vm.make_string(io_test_path));
    assert(!dofile(vm, "compiler/runtime_errors/io_closed_file.al"));
    assert(vm.current_thread()->error.trace_text().find("io.read: file is closed") != std::string::npos);
    assert(std::remove(io_test_path) == 0);

    VM invalid_mode_vm;
    register_standard_library(invalid_mode_vm);
    invalid_mode_vm.define_global("io_test_path", invalid_mode_vm.make_string(io_test_path));
    assert(!dofile(invalid_mode_vm, "compiler/runtime_errors/io_invalid_mode.al"));
    assert(invalid_mode_vm.current_thread()->error.trace_text().find("mode must be a standard C fopen mode") !=
           std::string::npos);
}

static void test_io_gc_closes_owned_files() {
    constexpr const char* io_test_path = "alang_io_gc_test.bin";
    std::remove(io_test_path);

    VM vm;
    register_standard_library(vm);
    vm.define_global("io_test_path", vm.make_string(io_test_path));
    assert(dofile(vm, "compiler/io_gc_close.al"));
    vm.gc.collect();
    assert(std::remove(io_test_path) == 0);
}

static void test_builtin_math() {
    constexpr const char* functions[] = {
        "abs",
        "fabs",
        "acos",
        "asin",
        "atan",
        "atan2",
        "acosh",
        "asinh",
        "atanh",
        "cos",
        "sin",
        "tan",
        "cosh",
        "sinh",
        "tanh",
        "exp",
        "exp2",
        "expm1",
        "log",
        "log10",
        "log2",
        "log1p",
        "pow",
        "sqrt",
        "cbrt",
        "hypot",
        "ceil",
        "floor",
        "trunc",
        "round",
        "nearbyint",
        "rint",
        "fmod",
        "remainder",
        "copysign",
        "nextafter",
        "fdim",
        "fmin",
        "fmax",
        "min",
        "max",
        "fma",
        "clamp",
        "frexp",
        "ldexp",
        "modf",
        "scalbn",
        "ilogb",
        "logb",
        "erf",
        "erfc",
        "tgamma",
        "lgamma",
        "isfinite",
        "isinf",
        "isnan",
        "isnormal",
        "signbit",
        "seed",
        "random",
        "random_int",
    };

    VM vm;
    StdoutCapture output(vm);
    assert(vm.find_global(MATH_GLOBAL_NAME) == nullptr);
    register_math(vm);
    const Value* math_value = vm.find_global(MATH_GLOBAL_NAME);
    assert(math_value != nullptr && math_value->is_class());
    ClassObject* math = math_value->as_class();
    assert(math->frozen && !math->newable);
    for (const char* function : functions) {
        const Value* field = math->find_field(function);
        assert(field != nullptr && field->is_c_function());
    }
    assert(math->find_field("pi")->is_float());
    assert(math->find_field("e")->is_float());
    assert(math->find_field("tau")->is_float());
    assert(math->find_field("inf")->is_float());
    assert(math->find_field("nan")->is_float());

    assert(dofile(vm, "compiler/math.al"));
    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> lines = output.lines();
    assert(lines.size() == 47);
    assert(std::all_of(lines.begin(), lines.end(), [](const std::string& line) { return line == "true"; }));

    VM all_vm;
    register_standard_library(all_vm);
    assert(all_vm.find_global(MATH_GLOBAL_NAME) != nullptr);
}

static void test_builtin_time() {
    constexpr const char* functions[] = {
        "now",
        "local",
        "gmt",
        "format",
    };

    VM vm;
    StdoutCapture output(vm);
    assert(vm.find_global(TIME_GLOBAL_NAME) == nullptr);
    register_time(vm);
    const Value* time_value = vm.find_global(TIME_GLOBAL_NAME);
    assert(time_value != nullptr && time_value->is_class());
    ClassObject* time = time_value->as_class();
    assert(time->frozen && !time->newable);
    for (const char* function : functions) {
        const Value* field = time->find_field(function);
        assert(field != nullptr && field->is_c_function());
    }
    const int fractional_slot = vm.loadstring("return time.gmt(0.25)");
    assert(vm.call(fractional_slot));
    const Value& fractional_value = vm.current_thread()->stack.at(fractional_slot);
    assert(fractional_value.is_instance());
    TimeStructObject* fractional = dynamic_cast<TimeStructObject*>(fractional_value.as_instance());
    assert(fractional != nullptr);
    assert(fractional->timestamp == 0.25);
    assert(fractional->utc_offset == 0);
    const Value* utc_offset = fractional->find_field("utc_offset");
    assert(utc_offset != nullptr && utc_offset->is_int() && utc_offset->as_int() == 0);
    vm.current_thread()->stack.truncate(0);

    assert(dofile(vm, "compiler/time.al"));
    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> lines = output.lines();
    assert(lines.size() == 27);
    assert(std::all_of(lines.begin(), lines.end(), [](const std::string& line) { return line == "true"; }));

    VM all_vm;
    register_standard_library(all_vm);
    assert(all_vm.find_global(TIME_GLOBAL_NAME) != nullptr);
}

static void test_builtin_os() {
    constexpr const char* functions[] = {
        "exit",
        "exec",
        "getenv",
        "cwd",
        "exists",
        "stat",
        "listdir",
        "mkdir",
        "remove",
        "rename",
        "base",
        "dir",
        "ext",
        "join",
    };

    VM isolated_vm;
    assert(isolated_vm.find_global(OS_GLOBAL_NAME) == nullptr);
    register_os(isolated_vm);
    assert(isolated_vm.find_global(OS_GLOBAL_NAME) != nullptr);

    const std::filesystem::path root = std::filesystem::absolute("build/os_test_workspace");
    std::error_code cleanup_error;
    std::filesystem::remove_all(root, cleanup_error);
    assert(!cleanup_error);
#ifdef _WIN32
    assert(_putenv_s("ALANG_OS_TEST_VALUE", "visible") == 0);
    const char* command = "cmd /d /c exit 7";
#else
    assert(setenv("ALANG_OS_TEST_VALUE", "visible", 1) == 0);
    const char* command = "exit 7";
#endif

    VM vm;
    StdoutCapture output(vm);
    register_standard_library(vm);
    const Value* os_value = vm.find_global(OS_GLOBAL_NAME);
    assert(os_value != nullptr && os_value->is_class());
    ClassObject* os = os_value->as_class();
    assert(os->frozen && !os->newable);
    for (const char* function : functions) {
        const Value* field = os->find_field(function);
        assert(field != nullptr && field->is_c_function());
    }
    const Value* separator = os->find_field("separator");
    assert(separator != nullptr && separator->is_string() && separator->as_string_view().size() == 1);

    vm.define_global("os_test_root", vm.make_string(root.u8string()));
    vm.define_global("os_test_cwd", vm.make_string(std::filesystem::current_path().u8string()));
    vm.define_global("os_test_exec", vm.make_string(command));
    assert(dofile(vm, "compiler/os.al"));
    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> lines = output.lines();
    assert(lines.size() == 36);
    assert(std::all_of(lines.begin(), lines.end(), [](const std::string& line) { return line == "true"; }));

    std::filesystem::remove_all(root, cleanup_error);
    assert(!cleanup_error);
#ifdef _WIN32
    assert(_putenv_s("ALANG_OS_TEST_VALUE", "") == 0);
#else
    assert(unsetenv("ALANG_OS_TEST_VALUE") == 0);
#endif
}

static void test_debug_locals() {
    VM vm;
    StdoutCapture output(vm);
    register_standard_library(vm);

    const Value* debug_value = vm.find_global(DEBUG_GLOBAL_NAME);
    assert(debug_value != nullptr && debug_value->is_class());
    ClassObject* debug = debug_value->as_class();
    assert(debug->frozen && !debug->newable);
    const Value* getlocal = debug->find_field("getlocal");
    assert(getlocal != nullptr && getlocal->is_c_function());
    const Value* getupvalue = debug->find_field("getupvalue");
    assert(getupvalue != nullptr && getupvalue->is_c_function());

    Compiler compiler(vm);
    const int slot = loadfile(compiler, "compiler/debug_locals.al");
    CompiledUnit& unit = compiled_unit(vm, slot);
    const auto inspect = std::find_if(unit.function_prototypes,
        unit.function_prototypes + unit.function_prototype_count,
        [](const RuntimeFunctionPrototype& prototype) { return std::string_view(prototype.name) == "inspect"; });
    assert(inspect != unit.function_prototypes + unit.function_prototype_count);
    const auto left = std::find_if(inspect->locals, inspect->locals + inspect->local_count,
        [](const RuntimeLocalDebugInfo& local) { return std::string_view(local.name) == "left"; });
    const auto right = std::find_if(inspect->locals, inspect->locals + inspect->local_count,
        [](const RuntimeLocalDebugInfo& local) { return std::string_view(local.name) == "right"; });
    assert(left != inspect->locals + inspect->local_count && right != inspect->locals + inspect->local_count);
    assert(left->slot == right->slot);
    assert(left->end_pc <= right->start_pc);
    assert(left->scope_depth == right->scope_depth);

    vm.gc.collect();
    assert(vm.call(slot));
    assert(vm.current_thread()->error.empty());
    const std::vector<std::string> lines = output.lines();
    assert(lines.size() == 39);
    assert(std::all_of(lines.begin(), lines.end(), [](const std::string& line) { return line == "true"; }));
}

static void test_pointer_width_boundaries() {
    VM vm;
    StdoutCapture output(vm);
    register_standard_library(vm);
    assert(dofile(vm, "compiler/pointer_width.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{"pointer width boundaries OK"}));
}

static void test_protected_call() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/protected_call.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "40",
                                  "2",
                                  "true",
                                  "true",
                                  "protected failure",
                                  "still alive",
                                  "true",
                              }));
}

static void test_io_protected_close() {
    constexpr const char* io_test_path = "alang_io_protected_close_test.bin";
    std::remove(io_test_path);

    VM vm;
    StdoutCapture output(vm);
    register_standard_library(vm);
    vm.define_global("io_test_path", vm.make_string(io_test_path));
    assert(dofile(vm, "compiler/io_protected_close.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{"true", "write failed"}));

    // On Windows this also verifies that the protected failure did not leave
    // the FILE handle open: an open file cannot be removed here.
    assert(std::remove(io_test_path) == 0);
}

static void test_builtin_thread() {
    VM vm;
    StdoutCapture output(vm);
    const Value* thread_class = vm.find_global(THREAD_GLOBAL_NAME);
    assert(thread_class != nullptr);
    assert(thread_class->is_class());
    assert(!thread_class->as_class()->newable);
    assert(thread_class->as_class()->find_field("create") != nullptr);
    assert(thread_class->as_class()->find_field("current") != nullptr);
    assert(thread_class->as_class()->find_method("run") != nullptr);
    assert(thread_class->as_class()->find_field("ready")->as_int() == static_cast<int>(ThreadState::Ready));
    assert(thread_class->as_class()->find_field("running")->as_int() == static_cast<int>(ThreadState::Running));
    assert(thread_class->as_class()->find_field("suspended")->as_int() == static_cast<int>(ThreadState::Suspended));
    assert(thread_class->as_class()->find_field("dead")->as_int() == static_cast<int>(ThreadState::Dead));

    assert(dofile(vm, "compiler/builtin_thread.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "object of thread",
                                  "true",
                                  "1",
                                  "0",
                                  "1",
                                  "2",
                                  "3",
                                  "object of thread",
                                  "0",
                                  "28",
                                  "12",
                                  "3",
                                  "42",
                                  "40",
                                  "true",
                                  "from worker",
                                  "true",
                                  "1",
                                  "true",
                              }));
}

static void test_thread_yield() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/thread_yield.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "0",
                                  "1",
                                  "first",
                                  "second",
                                  "2",
                                  "fixed",
                                  "7",
                                  "2",
                                  "null",
                                  "2",
                                  "done",
                                  "9",
                                  "3",
                                  "before",
                                  "after",
                              }));
}

static void test_recursive_thread_yield() {
    VM vm;
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/thread_permutations.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "abc",
                                  "acb",
                                  "bac",
                                  "bca",
                                  "cab",
                                  "cba",
                              }));
}

static void test_thread_array_permutations() {
    VM vm;
    register_array(vm);
    StdoutCapture output(vm);
    assert(dofile(vm, "compiler/thread_array_permutations.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "[1, 2, 3]",
                                  "[1, 3, 2]",
                                  "[2, 1, 3]",
                                  "[2, 3, 1]",
                                  "[3, 2, 1]",
                                  "[3, 1, 2]",
                              }));
}

static void test_loaded_file_can_yield() {
    VM vm;
    Compiler compiler(vm);
    const int chunk = loadfile(compiler, "compiler/yield_loaded_file.al");
    const std::filesystem::path target =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "yield_target.al";
    vm.current_thread()->stack.push(vm.make_string(target.string()));
    assert(vm.call(chunk, 1));
    assert(vm.current_thread()->stack.at(chunk).is_function());

    Thread* worker = vm.create_thread(vm.current_thread()->stack.at(chunk));
    assert(worker != nullptr);
    int result_count = 0;
    assert(vm.run(worker, result_count));
    assert(result_count == 1);
    assert(worker->state == ThreadState::Suspended);
    assert(vm.current_thread()->stack.at(vm.current_thread()->stack.size() - 1).as_int() == 1);
    assert(vm.run(worker, result_count));
    assert(result_count == 0);
    assert(worker->state == ThreadState::Dead);
}

static void test_class_temporary_root_during_method_allocation() {
    VM vm;
    StdoutCapture output(vm);
    Compiler compiler(vm);
    const int chunk_slot = loadfile(compiler, "compiler/class_temporary_root.al");
    vm.gc.set_next_collection(vm.gc.allocated_bytes() + sizeof(ClassObject));
    assert(vm.call(chunk_slot));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{"42"}));
}

static void test_c_function_method_override() {
    VM vm;
    StdoutCapture output(vm);
    Value native = vm.make_c_function(native_method_echo, 2);
    vm.define_global("nativeEcho", native);

    assert(dofile(vm, "compiler/c_function_method_override.al"));
    assert(vm.current_thread()->error.empty());
    assert((output.lines() == std::vector<std::string>{
                                  "native",
                              }));
}

static void test_chunk_varargs() {
    VM vm;
    Compiler compiler(vm);
    const int chunk = loadfile(compiler, "compiler/chunk_varargs.al");
    const ClosureObject* closure = vm.current_thread()->stack.at(chunk).as_closure();
    assert(closure->arity == 0);
    assert(closure->variadic);

    vm.current_thread()->stack.push(vm.make_string("alang.exe"));
    vm.current_thread()->stack.push(vm.make_string("script.al"));
    assert(vm.call(chunk, 2));
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.size() == 3);
    assert(vm.current_thread()->stack.at(0).as_string_view() == "alang.exe");
    assert(vm.current_thread()->stack.at(1).as_string_view() == "script.al");
    assert(vm.current_thread()->stack.at(2).is_null());
}

static void test_builtin_loaders() {
    VM vm;
    assert(vm.find_global("loadfile") != nullptr);
    assert(vm.find_global("dofile") == nullptr);
    Compiler compiler(vm);
    const int chunk = loadfile(compiler, "compiler/builtin_loaders.al");
    const std::filesystem::path target =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "loader_target.al";
    vm.current_thread()->stack.push(vm.make_string(target.string()));
    vm.current_thread()->stack.push(vm.make_string("first"));
    vm.current_thread()->stack.push(vm.make_string("second"));

    assert(vm.call(chunk, 3));
    assert(vm.current_thread()->error.empty());
    assert(vm.current_thread()->stack.size() == 3);
    assert(vm.current_thread()->stack.at(0).as_string_view() == "first");
    assert(vm.current_thread()->stack.at(1).as_string_view() == "second");
    assert(vm.current_thread()->stack.at(2).is_null());
}

static void test_import_modules() {
    VM vm;
    assert(vm.find_global(IMPORT_GLOBAL_NAME) != nullptr);
    assert(dofile(vm, "compiler/import_main.al"));
    Stack& stack = vm.current_thread()->stack;
    assert(stack.size() == 4);
    assert(stack.at(0).is_bool() && stack.at(0).as_bool());
    assert(stack.at(1).is_bool() && stack.at(1).as_bool());
    assert(stack.at(2).as_int() == 1);
    assert(stack.at(3).as_int() == 2);
    stack.truncate(0);

    VM stressed_vm;
    stressed_vm.gc.set_next_collection(0);
    assert(dofile(stressed_vm, "compiler/import_main.al"));
    assert(stressed_vm.current_thread()->stack.at(0).as_bool());
    assert(stressed_vm.current_thread()->stack.at(3).as_int() == 2);
    stressed_vm.current_thread()->stack.truncate(0);
    assert(dofile(stressed_vm, "compiler/import_multi_main.al"));
    assert(stressed_vm.current_thread()->stack.size() == 5);
    for (int i = 0; i < 5; ++i) {
        assert(stressed_vm.current_thread()->stack.at(i).as_bool());
    }

    // The VM cache, not the caller's stack, must keep the exports alive.
    vm.gc.collect();
    const std::filesystem::path exports_file =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "import_exports.al";
    stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
    stack.push(vm.make_string(exports_file.string()));
    assert(vm.call(0, 1));
    assert(stack.size() == 1 && stack.at(0).is_plain_object());
    const Object* cached_exports = stack.at(0).as_object();
    stack.truncate(0);
    vm.gc.collect();

    stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
    stack.push(vm.make_string((exports_file.parent_path() / "./import_exports.al").string()));
    assert(vm.call(0, 1));
    assert(stack.at(0).as_object() == cached_exports);
    stack.truncate(0);

    assert(dofile(vm, "compiler/import_multi_main.al"));
    assert(stack.size() == 5);
    for (int i = 0; i < 5; ++i) {
        assert(stack.at(i).as_bool());
    }
    stack.truncate(0);

    assert(dofile(vm, "compiler/import_forward.al"));
    assert(stack.size() == 2 && stack.at(0).is_plain_object() && stack.at(1).is_plain_object());
    stack.truncate(0);

    const std::filesystem::path many_file = exports_file.parent_path() / "import_many.al";
    stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
    stack.push(vm.make_string(many_file.string()));
    assert(vm.call(0, 1));
    assert(stack.size() == 2 && stack.at(0).is_plain_object() && stack.at(1).is_plain_object());
    const Object* first_export = stack.at(0).as_object();
    const Object* second_export = stack.at(1).as_object();
    stack.truncate(0);
    vm.gc.collect();
    stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
    stack.push(vm.make_string(many_file.string()));
    assert(vm.call(0, 1));
    assert(stack.size() == 2 && stack.at(0).as_object() == first_export && stack.at(1).as_object() == second_export);
    stack.truncate(0);

    Value effect_state = Value::from_plain_object(vm.allocate<PlainObject>());
    auto effect_root = vm.gc.root(effect_state);
    effect_state.as_plain_object()->set_field(vm.make_string("calls"), Value(std::int64_t{0}));
    vm.define_global("module_effect_state", effect_state);
    const std::filesystem::path effect_file = exports_file.parent_path() / "import_side_effect.al";
    for (int i = 0; i < 2; ++i) {
        stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
        stack.push(vm.make_string(effect_file.string()));
        assert(vm.call(0, 1));
        assert(stack.empty());
    }
    const Value* effect_calls = find_value_field(effect_state.as_plain_object()->fields, std::string_view("calls"));
    assert(effect_calls != nullptr && effect_calls->as_int() == 1);
    const std::filesystem::path null_file = exports_file.parent_path() / "import_null.al";
    stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
    stack.push(vm.make_string(null_file.string()));
    assert(vm.call(0, 1));
    assert(stack.size() == 1 && stack.at(0).is_null());
    stack.truncate(0);

    vm.add_import_directory(exports_file.parent_path().string());
    vm.define_global("relative_import_path", vm.make_string("import_exports.al"));
    const int virtual_chunk = vm.loadstring("return import(relative_import_path)");
    assert(vm.call(virtual_chunk));
    assert(stack.at(0).as_object() == cached_exports);
    stack.truncate(0);

    const auto expect_import_error = [&vm, &stack](std::string_view filename, std::string_view message) {
        const std::filesystem::path file =
            std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / filename;
        stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
        stack.push(vm.make_string(file.string()));
        assert(!vm.call(0, 1));
        const std::string trace = vm.current_thread()->error.trace_text();
        assert(trace.find(message) != std::string::npos);
        stack.truncate(0);
        vm.current_thread()->clear_error();
        return trace;
    };
    expect_import_error("import_missing.al", "cannot open file");
    expect_import_error("import_bad_parse.al", "parse error");
    expect_import_error("import_bad_compile.al", "compile error");
    expect_import_error("import_bad_runtime.al", "division by zero");
    expect_import_error("import_bad_runtime.al", "division by zero");
    const std::string cycle_trace = expect_import_error("import_cycle_a.al", "circular import");
    const std::filesystem::path cycle_directory = exports_file.parent_path();
    const std::string cycle_a = std::filesystem::weakly_canonical(cycle_directory / "import_cycle_a.al").string();
    const std::string cycle_b = std::filesystem::weakly_canonical(cycle_directory / "import_cycle_b.al").string();
    assert(cycle_trace.find("circular import: " + cycle_a + " -> " + cycle_b + " -> " + cycle_a) != std::string::npos);

    // A failed import must not leave a stale Loading entry.
    expect_import_error("import_cycle_a.al", "circular import");

    assert(!dofile(vm, "compiler/import_error_caller.al"));
    const std::string trace = vm.current_thread()->error.trace_text();
    assert(trace.find("import_bad_runtime.al") != std::string::npos);
    assert(trace.find("import_error_caller.al") != std::string::npos);
    vm.current_thread()->clear_error();

    Value retry_state = Value::from_plain_object(vm.allocate<PlainObject>());
    auto retry_root = vm.gc.root(retry_state);
    retry_state.as_plain_object()->set_field(vm.make_string("calls"), Value(std::int64_t{0}));
    vm.define_global("import_test_state", retry_state);
    expect_import_error("import_retry.al", "division by zero");
    const std::filesystem::path retry_file =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "import_retry.al";
    stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
    stack.push(vm.make_string(retry_file.string()));
    assert(vm.call(0, 1));
    assert(stack.at(0).is_plain_object());
    const Value* calls = find_value_field(stack.at(0).as_plain_object()->fields, std::string_view("calls"));
    assert(calls != nullptr && calls->as_int() == 2);
    stack.truncate(0);

    const std::filesystem::path class_file =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "import_class_exports.al";
    stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
    stack.push(vm.make_string(class_file.string()));
    assert(vm.call(0, 1));
    assert(stack.at(0).is_instance());
    stack.truncate(0);

    const int invalid_argument = vm.loadstring("import(42)");
    assert(!vm.call(invalid_argument));
    assert(vm.current_thread()->error.message().find("first argument must be string") != std::string_view::npos);
    vm.current_thread()->clear_error();
    stack.truncate(0);
}

static void test_import_directories() {
    const std::filesystem::path root =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "import_dirs";
    const std::filesystem::path caller = root / "caller";
    const std::filesystem::path user_one = root / "user_one";
    const std::filesystem::path user_two = root / "user_two";
    const std::filesystem::path standard = root / "standard";

    const auto import_origin = [](VM& vm, std::string_view name) {
        Stack& stack = vm.current_thread()->stack;
        stack.push(*vm.find_global(IMPORT_GLOBAL_NAME));
        stack.push(vm.make_string(name));
        assert(vm.call(0, 1));
        const Value* origin = find_value_field(stack.at(0).as_plain_object()->fields, std::string_view("origin"));
        assert(origin != nullptr);
        const std::string result(origin->as_string_view());
        stack.truncate(0);
        return result;
    };

    VM vm;
    vm.add_import_directory(user_one.string());
    vm.add_import_directory(user_two.string());
    vm.set_standard_module_directory(standard.string());
    vm.gc.collect(); // Configured directory strings must survive collection.
    assert(dofile(vm, "compiler/import_dirs/caller/main.al"));
    const Value* origin =
        find_value_field(vm.current_thread()->stack.at(0).as_plain_object()->fields, std::string_view("origin"));
    assert(origin != nullptr && origin->as_string_view() == "caller");
    vm.current_thread()->stack.truncate(0);

    // A virtual source has no caller directory; host paths retain insertion order.
    assert(import_origin(vm, "target.al") == "user_one");
    assert(import_origin(vm, "only_user.al") == "user_one");
    vm.clear_import_directories();
    assert(import_origin(vm, "target.al") == "standard");

    VM reversed;
    reversed.add_import_directory(user_two.string());
    reversed.add_import_directory(user_one.string());
    reversed.set_standard_module_directory(standard.string());
    assert(import_origin(reversed, "target.al") == "user_two");

    VM standard_only;
    standard_only.set_standard_module_directory(standard.string());
    assert(import_origin(standard_only, "target.al") == "standard");

    VM explicit_path;
    explicit_path.add_import_directory(user_one.string());
    explicit_path.set_standard_module_directory(standard.string());
    assert(!dofile(explicit_path, "compiler/import_dirs/caller/explicit_missing.al"));
    assert(explicit_path.current_thread()->error.trace_text().find("cannot open file") != std::string::npos);

    // loadfile must capture an absolute source path before the host changes cwd.
    VM moved_cwd;
    moved_cwd.set_standard_module_directory({});
    const int chunk = moved_cwd.loadfile(std::filesystem::relative(caller / "main.al").string());
    VM captured_directory;
    captured_directory.set_standard_module_directory({});
    captured_directory.add_import_directory(std::filesystem::relative(user_two).string());
    struct RestoreDirectory {
        std::filesystem::path original = std::filesystem::current_path();
        ~RestoreDirectory() { std::filesystem::current_path(original); }
    } restore_directory;
    std::filesystem::current_path(user_one);
    assert(moved_cwd.call(chunk));
    origin =
        find_value_field(moved_cwd.current_thread()->stack.at(0).as_plain_object()->fields, std::string_view("origin"));
    assert(origin != nullptr && origin->as_string_view() == "caller");
    assert(import_origin(captured_directory, "target.al") == "user_two");

    // Even though target.al exists in the current directory, import from a
    // virtual source must not silently search cwd.
    VM no_cwd;
    no_cwd.set_standard_module_directory({});
    const int virtual_chunk = no_cwd.loadstring("return import('target.al')");
    assert(!no_cwd.call(virtual_chunk));
    assert(no_cwd.current_thread()->error.trace_text().find("not found in import paths") != std::string::npos);
    no_cwd.current_thread()->clear_error();
    no_cwd.current_thread()->stack.truncate(0);
    const int explicit_chunk = no_cwd.loadstring("return import('./target.al')");
    assert(!no_cwd.call(explicit_chunk));
    assert(no_cwd.current_thread()->error.trace_text().find("requires a file-backed caller") != std::string::npos);
}

static void test_compiled_unit_lifetime_and_function_local_code() {
    VM vm;
    assert(vm.find_global("dostring") == nullptr);
    const std::size_t permanent_objects = vm.gc.object_count();

    for (int i = 0; i < 20; ++i) {
        assert(aux::dostring(vm, "return 1"));
        assert(vm.current_thread()->stack.size() == 1);
        assert(vm.current_thread()->stack.at(0).as_int() == 1);
        vm.current_thread()->stack.truncate(0);
        vm.gc.collect();
        assert(vm.gc.object_count() == permanent_objects);
    }

    Compiler compiler(vm);
    const int chunk = compiler.compile(Parser(R"(
fun choose(value) {
    if (value) { return 1 }
    return 2
}
fun repeat(value) {
    while (value < 3) { value = value + 1 }
    return value
}
return fun() { return choose(true) + repeat(0) }
)")
            .parse_program());
    CompiledUnit* unit = vm.current_thread()->stack.at(chunk).as_closure()->unit;
    assert(unit != nullptr);
    assert(unit->function_prototype_count == 4);
    assert(std::string_view(unit->function_prototypes[0].name).empty());
    assert(std::string_view(unit->function_prototypes[1].name) == "choose");
    assert(std::string_view(unit->function_prototypes[2].name) == "repeat");
    assert(std::string_view(unit->function_prototypes[3].name).empty());
    for (const RuntimeFunctionPrototype& prototype : copied(unit->function_prototypes, unit->function_prototype_count)) {
        for (const Instruction instruction : copied(prototype.code, prototype.code_size)) {
            const Op op = GET_OP(instruction);
            if (op == Op::Jump) {
                assert(static_cast<std::size_t>(GET_Ax(instruction)) < prototype.code_size);
            }
        }
    }

    assert(vm.call(chunk));
    assert(vm.current_thread()->stack.at(chunk).is_function());
    assert(vm.current_thread()->stack.at(chunk).as_closure()->unit == unit);
    vm.gc.collect();
    assert(vm.current_thread()->stack.at(chunk).as_closure()->unit == unit);
    assert(std::string_view(unit->function_prototypes[1].name) == "choose");
    assert(std::string_view(unit->function_prototypes[2].name) == "repeat");
    assert(vm.call(chunk));
    assert(vm.current_thread()->stack.at(chunk).as_int() == 4);

    VM class_vm;
    Compiler class_compiler(class_vm);
    const int class_chunk = class_compiler.compile(Parser(R"(
class Retained {
    fun value(self) { return 7 }
}
return Retained
)")
            .parse_program());
    CompiledUnit* class_unit = class_vm.current_thread()->stack.at(class_chunk).as_closure()->unit;
    assert(std::string_view(class_unit->function_prototypes[1].name) == "Retained.value");
    assert(class_vm.call(class_chunk));
    assert(class_vm.current_thread()->stack.at(class_chunk).is_class());
    ClosureObject* method = class_vm.current_thread()->stack.at(class_chunk).as_class()->find_method("value");
    assert(method != nullptr);
    assert(method->unit == class_unit);
    class_vm.gc.collect();
    assert(std::string_view(class_unit->function_prototypes[1].name) == "Retained.value");
    method = class_vm.current_thread()->stack.at(class_chunk).as_class()->find_method("value");
    assert(method != nullptr);
    assert(method->unit == class_unit);
}

static void test_source_locations_and_loadstring_names() {
    VM vm;
    const int first = vm.loadstring("return 1");
    CompiledUnit& first_unit = compiled_unit(vm, first);
    assert(std::string_view(first_unit.source_name) == "<dostring:1>");
    for (const RuntimeFunctionPrototype& prototype :
        copied(first_unit.function_prototypes, first_unit.function_prototype_count)) {
        assert(prototype.line_count == prototype.code_size);
    }
    vm.current_thread()->stack.truncate(0);

    const int second = vm.loadstring("var value = 1\nreturn value");
    CompiledUnit& second_unit = compiled_unit(vm, second);
    assert(std::string_view(second_unit.source_name) == "<dostring:2>");
    const RuntimeFunctionPrototype& root = second_unit.function_prototypes[0];
    assert(std::find(root.lines, root.lines + root.line_count, std::uint32_t{2}) != root.lines + root.line_count);
    assert(vm.call(second));
    vm.current_thread()->stack.truncate(0);

    const int failing = vm.loadstring("var value = 1\nreturn value / 0");
    assert(!vm.call(failing));
    assert(vm.current_thread()->error.get()->trace_text().find("<dostring:3>:2: division by zero") !=
           std::string::npos);

    vm.current_thread()->clear_error();
    vm.current_thread()->stack.truncate(0);
    const std::filesystem::path file =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "loader_target.al";
    const int loaded_file = vm.loadfile(file.string());
    assert(std::string_view(compiled_unit(vm, loaded_file).source_name) ==
           std::filesystem::weakly_canonical(file).string());

    const std::filesystem::path trace_file =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "compiler" / "runtime_trace.al";

    VM trace_vm;
    const int trace_chunk = trace_vm.loadfile(trace_file.string());
    const CompiledUnit& trace_unit = compiled_unit(trace_vm, trace_chunk);
    assert(std::string_view(trace_unit.function_prototypes[1].name) == "leaf");
    assert(std::string_view(trace_unit.function_prototypes[2].name) == "middle");
    assert(std::string_view(trace_unit.function_prototypes[3].name) == "outer");
    assert(!trace_vm.call(trace_chunk));
    assert_nested_runtime_trace(trace_vm.current_thread()->error.get()->trace_text(),
        std::filesystem::weakly_canonical(trace_file).string());

    VM native_vm;
    const int native_chunk = native_vm.loadstring("loadfile(1)", "native_trace.al");
    assert(!native_vm.call(native_chunk));
    const std::string native_trace = native_vm.current_thread()->error.get()->trace_text();
    assert(native_trace.find("native_trace.al:1: loadfile: first argument must be string") == 0);
    assert(native_trace.find("stack traceback:\n    [C]: in cfunction@0x") != std::string_view::npos);
    assert(native_trace.find("native_trace.al:1: in chunk") != std::string_view::npos);

    VM worker_vm;
    const int worker_chunk = worker_vm.loadfile(trace_file.string());
    Thread* worker = worker_vm.create_thread(worker_vm.current_thread()->stack.at(worker_chunk));
    int result_count = 0;
    assert(!worker_vm.run(worker, result_count));
    assert(worker->state == ThreadState::Dead);
    assert_nested_runtime_trace(worker->error.get()->trace_text(),
        std::filesystem::weakly_canonical(trace_file).string());
}

static void test_numeric_from() {
    VM vm;
    Compiler compiler(vm);
    const int slot = loadfile(compiler, "compiler/numeric_from.al");
    assert(vm.call(slot));
    for (int index = 0; index < 12; ++index) {
        const Value result = vm.current_thread()->stack.at(slot + index);
        assert(result.is_bool() && result.as_bool());
    }

    const auto expect_error = [](std::string_view source, const Value& bad, std::string_view message) {
        VM failing_vm;
        failing_vm.define_global("bad", bad);
        const int failing_slot = failing_vm.loadstring(source);
        assert(!failing_vm.call(failing_slot));
        assert(failing_vm.current_thread()->error.message() == message);
    };
    expect_error("return int.from('abc')", Value::null(), "int.from cannot parse string");
    expect_error("return float.from('abc')", Value::null(), "float.from cannot parse string");
    expect_error("return int.from('9223372036854775808')", Value::null(), "int.from string is outside numeric range");
    expect_error("return int.from(true)", Value::null(), "int.from argument must be int, float or string");
    expect_error("return float.from(true)", Value::null(), "float.from argument must be int, float or string");
    expect_error("return int.from()", Value::null(), "int.from expects 1 arguments");
    expect_error("return float.from(1, 2)", Value::null(), "float.from expects 1 arguments");
}

static void test_type_system_and_error_objects() {
    VM type_vm;
    const auto assert_type_global = [&type_vm](std::string_view name, ClassObject* expected) {
        const Value* value = type_vm.find_global(name);
        assert(value != nullptr && value->is_class() && value->as_class() == expected);
    };
    assert_type_global("bool", type_vm.bool_class);
    assert_type_global("int", type_vm.int_class);
    assert_type_global("float", type_vm.float_class);
    assert_type_global("function", type_vm.function_class);
    assert_type_global("cfunction", type_vm.c_function_class);
    assert_type_global("string", type_vm.string_class);
    assert_type_global("class_t", type_vm.class_class);
    assert_type_global("object", type_vm.object_class);
    ClassObject* builtin_type_classes[] = {
        type_vm.null_class,
        type_vm.bool_class,
        type_vm.int_class,
        type_vm.float_class,
        type_vm.function_class,
        type_vm.c_function_class,
        type_vm.string_class,
        type_vm.class_class,
        type_vm.object_class,
        type_vm.thread_class,
        type_vm.error_class,
    };
    for (const ClassObject* class_value : builtin_type_classes) {
        assert(class_value != nullptr && class_value->frozen);
    }
    assert(!type_vm.main_thread->frozen);
    assert(type_vm.find_global("null_t") == nullptr);
    assert(type_vm.type_of(Value::null()) == type_vm.null_class);
    assert(type_vm.is_instance_of(Value::from_instance(type_vm.main_thread), type_vm.object_class));
    assert(!type_vm.is_instance_of(Value::from_class(type_vm.object_class), type_vm.object_class));
    const int type_chunk =
        type_vm.loadstring("class Base {}\n"
                           "class Child extends Base {}\n"
                           "fun script_function() {}\n"
                           "var value = new Child\n"
                           "return value is Child, value is Base, Child.inherits(Base), Base.inherits(Child), "
                           "Child.inherits(Child), type(value) == Child, 'text' is string, type('text') == string, "
                           "1 is int, 1.5 is float, true is bool, null is string, null is type(null), "
                           "script_function is function, print is cfunction, print is function, "
                           "Child is class_t, type(Child) == class_t, type(error) == class_t, "
                           "cfunction.inherits(function), function.inherits(cfunction), "
                           "value is object, {} is object, [1] is object, thread.current() is object, "
                           "Child is object, 'text' is object, null is object, Child.inherits(object)");
    assert(type_vm.call(type_chunk));
    constexpr bool expected_types[] = {
        true,
        true,
        true,
        false,
        true,
        true,
        true,
        true,
        true,
        true,
        true,
        false,
        true,
        true,
        true,
        true,
        true,
        true,
        true,
        true,
        false,
        true,
        true,
        true,
        true,
        false,
        false,
        false,
        false,
    };
    for (std::size_t index = 0; index < std::size(expected_types); ++index) {
        assert(type_vm.current_thread()->stack.at(type_chunk + static_cast<int>(index)).as_bool() ==
               expected_types[index]);
    }

    VM error_vm;
    const int failing = error_vm.loadstring(R"(
fun leaf() {
    error.raise('explicit failure')
}
leaf()
)",
        "raise_test.al");
    assert(!error_vm.call(failing));
    ErrorObject* raised = error_vm.current_thread()->error.get();
    assert(raised != nullptr);
    assert(raised->frozen);
    assert(raised->class_value == error_vm.error_class);
    assert(raised->message() == "explicit failure");
    assert(raised->frame_count() == 3);
    const std::string trace = raised->trace_text();
    assert(trace.find("raise_test.al:3: explicit failure") == 0);
    assert(trace.find("raise_test.al:3: in function 'leaf'") != std::string::npos);
    assert(trace.find("raise_test.al:5: in chunk") != std::string::npos);

    const Value raised_value = error_vm.current_thread()->error.as_value();
    error_vm.define_global("raised", raised_value);
    error_vm.current_thread()->clear_error();
    error_vm.current_thread()->stack.truncate(0);
    const int inspect = error_vm.loadstring("return raised is error, raised.message, raised.trace()");
    assert(error_vm.call(inspect));
    assert(error_vm.current_thread()->stack.at(inspect).as_bool());
    assert(error_vm.current_thread()->stack.at(inspect + 1).as_string_view() == "explicit failure");
    assert(error_vm.current_thread()->stack.at(inspect + 2).as_string_view() == trace);

    error_vm.current_thread()->stack.truncate(0);
    const int rethrow = error_vm.loadstring("error.raise(raised)", "rethrow_test.al");
    assert(!error_vm.call(rethrow));
    assert(error_vm.current_thread()->error.get() == raised);
    assert(error_vm.current_thread()->error.trace_text() == trace);

    VM invalid_vm;
    const int invalid = invalid_vm.loadstring("error.raise(1)");
    assert(!invalid_vm.call(invalid));
    assert(invalid_vm.current_thread()->error.message() == "error.raise expects string or error");

    invalid_vm.current_thread()->clear_error();
    invalid_vm.current_thread()->stack.truncate(0);
    const int invalid_is = invalid_vm.loadstring("return 1 is 1");
    assert(!invalid_vm.call(invalid_is));
    assert(invalid_vm.current_thread()->error.message() == "right operand of 'is' must be class, got int");

    invalid_vm.current_thread()->clear_error();
    invalid_vm.current_thread()->stack.truncate(0);
    const int invalid_type = invalid_vm.loadstring("type()");
    assert(!invalid_vm.call(invalid_type));
    assert(invalid_vm.current_thread()->error.message() == "type expects 1 argument");
}

static void assert_compile_error(std::string_view filename, std::string_view expected_error = {}) {
    bool failed = false;
    try {
        VM vm;
        Compiler compiler(vm);
        loadfile(compiler, filename);
    } catch (const CompileError& exception) {
        failed = expected_error.empty() || std::string(exception.what()).find(expected_error) != std::string::npos;
    }
    assert(failed);
}

static void test_algorithm_correctness() {
    const auto check = [](std::string_view filename, const std::vector<std::string>& expected) {
        VM vm;
        register_standard_library(vm);
        StdoutCapture output(vm);
        assert(dofile(vm, filename));
        assert(vm.current_thread()->error.empty());
        assert(output.lines() == expected);
    };

    check("compiler/algorithms_number_theory.al", {"6", "23", "37", "168", "76127", "1"});
    check("compiler/algorithms_numeric.al", {"true", "true", "true", "true", "true"});
    check("compiler/algorithms_sort.al", {"[-5, -1, 0, 2, 3, 3, 9, 9]", "true", "[9, -1, 9, 3, 0, -5, 2, 3]"});
    check("compiler/algorithms_recursion.al", {"true", "55", "6765", "4"});
    check("compiler/algorithms_matrix.al", {"58", "64", "139", "154"});
    check("compiler/algorithms_string_search.al", {"10", "2", "null", "0", "null", "true"});
}

static void test_compile_errors() {
    assert_compile_error("compiler/compile_errors/assign_undefined.al");
    assert_compile_error("compiler/compile_errors/redeclare_variable.al");
    assert_compile_error("compiler/compile_errors/duplicate_declaration.al");
    assert_compile_error("compiler/compile_errors/break_outside_loop.al");
    assert_compile_error("compiler/compile_errors/continue_outside_loop.al");
    assert_compile_error("compiler/compile_errors/duplicate_parameter.al");
    assert_compile_error("compiler/compile_errors/varargs_in_fixed_function.al");
    assert_compile_error("compiler/compile_errors/duplicate_method.al");
    assert_compile_error("compiler/compile_errors/missing_receiver.al",
        "method 'method' must declare a receiver parameter");
    assert_compile_error("compiler/compile_errors/if_block_local.al", "undefined variable 'hidden'");
    assert_compile_error("compiler/compile_errors/while_block_local.al", "undefined variable 'hidden'");
    assert_compile_error("compiler/compile_errors/for_block_local.al", "undefined variable 'hidden'");
    assert_compile_error("compiler/compile_errors/duplicate_for_variable.al", "variable 'item' is already declared");
    assert_compile_error("compiler/compile_errors/standalone_block_local.al", "undefined variable 'hidden'");
}

int main() {
    test_decoded_literals();
    test_compile_and_run_program();
    test_multiline_delimiters();
    test_boolean_operations();
    test_number_cannot_convert_to_bool();
    test_object_boolean_conversion();
    test_conditional_expression_and_bool_metamethod();
    test_null_coalescing();
    test_if_statement();
    test_block_scopes_and_closed_upvalues();
    test_returns_close_upvalues_only_when_compiled();
    test_runtime_error_unwind_closes_upvalues();
    test_register_reuse();
    test_target_registers_and_constant_reuse();
    test_immediate_and_direct_test();
    test_packed_string_escape();
    test_prehashed_lookup_constants();
    test_while_break_and_continue();
    test_nested_while();
    test_for_iterators();
    test_range();
    test_native_range_and_gc();
    test_for_closures();
    test_function_definition_and_call();
    test_flexible_function_arguments();
    test_variadic_functions_and_forwarding();
    test_variadic_prefix();
    test_return_call_results();
    test_call_argument_expansion();
    test_variadic_c_functions_and_methods();
    test_recursive_function();
    test_call_depth_limit();
    test_function_implicit_return_and_call_statement();
    test_call_and_return_result_adjustment();
    test_anonymous_functions();
    test_arrow_function_shorthand();
    test_multiple_assignment_and_returns();
    test_compound_assignment();
    test_null_coalescing_assignment();
    test_multiple_variable_declaration();
    test_lua_style_closures_and_multilevel_upvalues();
    test_string_members();
    test_string_library();
    test_class_and_object_runtime();
    test_member_call_argument_encoding();
    test_member_call_large_constant_pool();
    test_class_inheritance();
    test_call_metamethod();
    test_member_metamethods();
    test_plain_objects();
    test_object_literals_and_value_keys();
    test_weak_field_api();
    test_array_literals();
    test_object_index_access();
    test_freeze_and_unfreeze();
    test_missing_member_reads();
    test_binary_metamethods_and_stable_array_sort();
    test_arithmetic_metamethods();
    test_bitwise_and_unary_metamethods();
    test_multiple_compile_chunks();
    test_chunk_varargs();
    test_builtin_loaders();
    test_import_modules();
    test_import_directories();
    test_compiled_unit_lifetime_and_function_local_code();
    test_source_locations_and_loadstring_names();
    test_numeric_from();
    test_type_system_and_error_objects();
    test_vm_globals();
    test_builtin_print();
    test_builtin_array();
    test_array_unpack();
    test_builtin_array_methods();
    test_array_gc_backed_storage();
    test_algorithm_correctness();
    test_builtin_bytes();
    test_bytes_gc_backed_storage();
    test_builtin_io();
    test_io_closed_file_error();
    test_io_gc_closes_owned_files();
    test_builtin_math();
    test_builtin_time();
    test_builtin_os();
    test_debug_locals();
    test_pointer_width_boundaries();
    test_protected_call();
    test_io_protected_close();
    test_builtin_thread();
    test_thread_yield();
    test_recursive_thread_yield();
    test_thread_array_permutations();
    test_loaded_file_can_yield();
    test_class_temporary_root_during_method_allocation();
    test_c_function_method_override();
    assert_bool_runtime_error("compiler/runtime_errors/bool_if_int.al");
    assert_bool_runtime_error("compiler/runtime_errors/bool_while_int.al");
    assert_function_runtime_error("compiler/runtime_errors/call_non_function.al", "call target must be function");
    assert_function_runtime_error("compiler/runtime_errors/for_non_callable.al",
        "iterator must be function or callable object");
    assert_function_runtime_error("compiler/runtime_errors/for_missing_call.al",
        "iterator object has no '__call' field");
    assert_function_runtime_error("compiler/runtime_errors/for_non_function_call.al",
        "iterator '__call' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/for_non_function_iter.al",
        "'__iter' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/for_invalid_iter_result.al",
        "iterator '__iter' must return function or callable object");
    assert_function_runtime_error("compiler/runtime_errors/call_metamethod_non_function.al",
        "'__call' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/get_metamethod_non_function.al",
        "'__get' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/set_metamethod_non_function.al",
        "'__set' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/freeze_modify_field.al", "cannot modify frozen object");
    assert_function_runtime_error("compiler/runtime_errors/freeze_add_field.al", "cannot modify frozen object");
    assert_function_runtime_error("compiler/runtime_errors/freeze_index_field.al", "cannot modify frozen object");
    assert_function_runtime_error("compiler/runtime_errors/freeze_class_field.al", "cannot modify frozen object");
    assert_function_runtime_error("compiler/runtime_errors/freeze_non_object.al", "freeze expects 1 object argument");
    assert_function_runtime_error("compiler/runtime_errors/frozen_builtin_class.al", "cannot modify frozen object");
    assert_array_runtime_error("compiler/runtime_errors/frozen_array_class.al", "cannot modify frozen object");
    assert_function_runtime_error("compiler/runtime_errors/comparison_metamethod_non_function.al",
        "'__cmp' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/comparison_metamethod_non_int.al",
        "'__cmp' must return int");
    assert_function_runtime_error("compiler/runtime_errors/comparison_metamethod_no_result.al",
        "'__cmp' must return int");
    assert_function_runtime_error("compiler/runtime_errors/arithmetic_metamethod_non_function.al",
        "'__add' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/arithmetic_metamethod_invalid_direction.al",
        "int has no member 'x'");
    assert_function_runtime_error("compiler/runtime_errors/arithmetic_non_numeric.al",
        "arithmetic operand must be int or float");
    assert_function_runtime_error("compiler/runtime_errors/arithmetic_object_without_metamethod.al",
        "arithmetic operand must be int or float");
    assert_function_runtime_error("compiler/runtime_errors/bitwise_metamethod_non_function.al",
        "'__band' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/bitwise_non_int.al", "bitwise operand must be int");
    assert_function_runtime_error("compiler/runtime_errors/bitwise_object_without_metamethod.al",
        "bitwise operand must be int");
    assert_function_runtime_error("compiler/runtime_errors/unary_metamethod_non_function.al",
        "'__neg' field must be function");
    assert_function_runtime_error("compiler/runtime_errors/unary_non_numeric.al",
        "unary - operand must be int or float");
    assert_function_runtime_error("compiler/runtime_errors/unary_object_without_metamethod.al",
        "unary - operand must be int or float");
    assert_function_runtime_error("compiler/runtime_errors/comparison_non_orderable.al",
        "comparison operands must both be numeric or string");
    assert_function_runtime_error("compiler/runtime_errors/comparison_object_without_metamethod.al",
        "comparison operands must both be numeric or string");
    assert_function_runtime_error("compiler/runtime_errors/missing_string_member.al", "string has no member 'missing'");
    assert_function_runtime_error("compiler/runtime_errors/missing_int_member.al", "int has no member 'size'");
    assert_function_runtime_error("compiler/runtime_errors/read_method.al",
        "member 'sub' is a method and must be called");
    assert_function_runtime_error("compiler/runtime_errors/call_field.al",
        "member 'size' is a method and must be called");
    assert_function_runtime_error("compiler/runtime_errors/sub_too_few_arguments.al",
        "string.sub expects 1 or 2 arguments");
    assert_function_runtime_error("compiler/runtime_errors/sub_too_many_arguments.al",
        "string.sub expects 1 or 2 arguments");
    assert_function_runtime_error("compiler/runtime_errors/sub_invalid_start.al", "string.sub indices must be int");
    assert_function_runtime_error("compiler/runtime_errors/sub_invalid_end.al", "string.sub indices must be int");
    assert_function_runtime_error("compiler/runtime_errors/string_concat_non_string.al",
        "string.concat arguments must be string");
    assert_array_runtime_error("compiler/runtime_errors/string_join_non_string.al",
        "string.join iterable values must be string");
    assert_array_runtime_error("compiler/runtime_errors/string_split_empty_separator.al",
        "string.split separator cannot be empty");
    assert_function_runtime_error("compiler/runtime_errors/new_non_class.al", "new expects class value, got int");
    assert_function_runtime_error("compiler/runtime_errors/extend_non_class.al",
        "extends expects class value, got int");
    assert_function_runtime_error("compiler/runtime_errors/missing_class_member.al",
        "class Item has no member 'missing'");
    assert_function_runtime_error("compiler/runtime_errors/call_class_field.al", "member 'value' is not callable");
    assert_function_runtime_error("compiler/runtime_errors/class_field_not_instance_field.al",
        "object Item has no member 'value'");
    assert_function_runtime_error("compiler/runtime_errors/missing_object_member.al", "has no member 'missing'");
    assert_function_runtime_error("compiler/runtime_errors/read_object_method.al",
        "member 'get' is a method and must be called");
    assert_function_runtime_error("compiler/runtime_errors/call_object_field.al", "member 'value' is not callable");
    assert_function_runtime_error("compiler/runtime_errors/missing_uninitialized_field.al", "has no member 'called'");
    assert_array_runtime_error("compiler/runtime_errors/new_array.al", "class array cannot be used with new");
    assert_array_runtime_error("compiler/runtime_errors/new_array_subclass.al",
        "class NativeArray cannot be used with new");
    assert_array_runtime_error("compiler/runtime_errors/array_get_out_of_range.al", "array.get index out of range");
    assert_array_runtime_error("compiler/runtime_errors/array_set_out_of_range.al", "array.set index out of range");
    assert_array_runtime_error("compiler/runtime_errors/array_get_invalid_index.al", "array.get index must be int");
    assert_array_runtime_error("compiler/runtime_errors/array_resize_negative.al",
        "array.resize size must be non-negative");
    assert_array_runtime_error("compiler/runtime_errors/array_resize_invalid_size.al", "array.resize size must be int");
    assert_array_runtime_error("compiler/runtime_errors/array_pop_empty.al", "array.pop cannot pop an empty array");
    assert_array_runtime_error("compiler/runtime_errors/array_insert_out_of_range.al",
        "array.insert index out of range");
    assert_array_runtime_error("compiler/runtime_errors/array_remove_at_out_of_range.al",
        "array.remove_at index out of range");
    assert_array_runtime_error("compiler/runtime_errors/array_sort_by_non_function.al",
        "array.sort_by key must be function");
    assert_array_runtime_error("compiler/runtime_errors/array_sort_by_non_orderable_key.al",
        "comparison operands must both be numeric or string");
    assert_array_runtime_error("compiler/runtime_errors/array_sort_incomparable.al",
        "comparison operands must both be numeric or string");
    assert_bytes_runtime_error("compiler/runtime_errors/bytes_read_out_of_range.al",
        "bytes.read_i32 offset out of range");
    assert_bytes_runtime_error("compiler/runtime_errors/bytes_write_u8_out_of_range.al",
        "bytes.write_u8 value out of range");
    assert_bytes_runtime_error("compiler/runtime_errors/bytes_invalid_endian.al",
        "endian must be bytes.little_endian or bytes.big_endian");
    assert_bytes_runtime_error("compiler/runtime_errors/bytes_hex_odd_length.al",
        "bytes.from_hex expects an even number of hexadecimal digits");
    assert_bytes_runtime_error("compiler/runtime_errors/bytes_hex_invalid_digit.al",
        "bytes.from_hex contains a non-hexadecimal character");
    assert_function_runtime_error("compiler/runtime_errors/main_thread_yield.al",
        "yield is not allowed on the main thread");
    assert_function_runtime_error("compiler/runtime_errors/resume_thread_with_arguments.al",
        "resuming a suspended thread does not accept arguments");
    test_compile_errors();
    return 0;
}
