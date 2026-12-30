#include "subprocess.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using alang::test::ProcessResult;
using alang::test::run_process;
using alang::test::run_process_with_input;

namespace {

std::filesystem::path script_path(const char* filename) {
    return std::filesystem::path(__FILE__).parent_path() / "scripts" / "cli" / filename;
}

std::size_t occurrence_count(std::string_view text, std::string_view value) {
    std::size_t result = 0;
    std::size_t position = 0;
    while ((position = text.find(value, position)) != std::string_view::npos) {
        ++result;
        position += value.size();
    }
    return result;
}

void test_file(const std::filesystem::path& executable) {
    const std::filesystem::path script = script_path("file.al");
    const ProcessResult result = run_process(executable, {script.string(), "first", "second"});
    assert(result.exit_code == 0);
    const std::string expected = executable.string() + "\n" + script.string() + "\nfirst\nsecond\nfile mode\n3\n";
    assert(result.output == expected);
}

void test_import(const std::filesystem::path& executable) {
    const ProcessResult result = run_process(executable, {script_path("import.al").string()}, true);
    assert(result.exit_code == 0);
    assert(result.output == "shared module\n1\n");
}

void test_command(const std::filesystem::path& executable) {
    const std::string source = "var executable, option, code, first, second = ...; "
                               "print(executable); print(option); print(code.size()); print(first); print(second)";
    const ProcessResult result = run_process(executable, {"-c", source, "first", "second"});
    assert(result.exit_code == 0);
    const std::string expected = executable.string() + "\n-c\n" + std::to_string(source.size()) + "\nfirst\nsecond\n";
    assert(result.output == expected);
}

void test_disassembly(const std::filesystem::path& executable) {
    ProcessResult result = run_process(executable, {"-s", "-c", "var value = 1 / 0"}, true);
    assert(result.exit_code == 0);
    assert(result.output.find("=== function prototypes") != std::string::npos);
    assert(result.output.find("Div") != std::string::npos);
    assert(result.output.find("runtime error") == std::string::npos);

    result = run_process(executable, {"-s", script_path("file.al").string()}, true);
    assert(result.exit_code == 0);
    assert(result.output.find("=== P0 bytecode") != std::string::npos);
    assert(result.output.find("file mode\n") == std::string::npos);
}

void test_bytecode_file(const std::filesystem::path& executable) {
    const std::filesystem::path source = script_path("bytecode.al");
    const std::filesystem::path output =
        std::filesystem::temp_directory_path() /
        ("alang-bytecode-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::filesystem::path source_without_extension = output.string() + "-source";
    const std::filesystem::path source_with_bytecode_extension = output.string() + "-source.alc";
    std::filesystem::copy_file(script_path("file.al"), source_without_extension);
    std::filesystem::copy_file(script_path("file.al"), source_with_bytecode_extension);
    assert(run_process(executable, {source_without_extension.string(), "roundtrip"}, true).exit_code == 0);
    assert(run_process(executable, {source_with_bytecode_extension.string(), "roundtrip"}, true).exit_code == 0);
    assert(run_process(executable, {"-o", output.string(), source_with_bytecode_extension.string()}, true).exit_code == 0);
    std::filesystem::remove(output);
    const ProcessResult compiled = run_process(executable, {"-o", output.string(), source.string()}, true);
    assert(compiled.exit_code == 0 && compiled.output.empty());
    assert(std::filesystem::is_regular_file(output));
    {
        std::FILE* file = std::fopen(output.string().c_str(), "rb");
        assert(file != nullptr);
        assert(std::fgetc(file) == 0xFF);
        assert(std::fgetc(file) == 0xFE);
        assert(std::fgetc(file) == 0xFD);
        assert(std::fgetc(file) == 0xFC);
        assert(std::fseek(file, 12, SEEK_SET) == 0);
        assert(std::fgetc(file) == 2);
        assert(std::fgetc(file) == 0);
        assert(std::fgetc(file) == 0);
        assert(std::fgetc(file) == 0);
        assert(std::fclose(file) == 0);
    }
    const ProcessResult source_run = run_process(executable, {source.string(), "roundtrip"}, true);
    const ProcessResult binary_run = run_process(executable, {output.string(), "roundtrip"}, true);
    assert(source_run.exit_code == 0 && binary_run.exit_code == 0);
    assert(source_run.output == binary_run.output);
    assert(binary_run.output.find("42\nroundtrip\n") != std::string::npos);

    const ProcessResult listing = run_process(executable, {"-s", output.string()}, true);
    assert(listing.exit_code == 0);
    assert(listing.output.find("=== function prototypes") != std::string::npos);
    assert(listing.output.find(source.string()) != std::string::npos);
    assert(listing.output.find("CallMember") != std::string::npos);
    assert(listing.output.find("name=K") != std::string::npos);

    const std::filesystem::path error_source = script_path("runtime_error.al");
    assert(run_process(executable, {"-o", output.string(), error_source.string()}, true).exit_code == 0);
    const ProcessResult error_run = run_process(executable, {output.string()}, true);
    assert(error_run.exit_code != 0);
    assert(error_run.output.find(error_source.string() + ":2: division by zero") != std::string::npos);

    const ProcessResult rejected_output = run_process(executable, {"-o", output.string(), output.string()}, true);
    assert(rejected_output.exit_code != 0);
    assert(rejected_output.output.find("requires a source file") != std::string::npos);

    const ProcessResult string_compiled =
        run_process(executable, {"-o", output.string(), "-c", "print('binary only')"}, true);
    assert(string_compiled.exit_code == 0 && string_compiled.output.empty());
    const ProcessResult string_run = run_process(executable, {output.string()}, true);
    assert(string_run.exit_code == 0 && string_run.output == "binary only\n");

    assert(run_process(executable,
               {"-o", output.string(), "-c", "if (1 < 2 and 4 >= 3) { print(10 % 3 + 2) }"}, true)
               .exit_code == 0);
    const ProcessResult immediate_run = run_process(executable, {output.string()}, true);
    assert(immediate_run.exit_code == 0 && immediate_run.output == "3\n");
    const ProcessResult immediate_listing = run_process(executable, {"-s", output.string()}, true);
    assert(immediate_listing.exit_code == 0);
    assert(immediate_listing.output.find("TestCompare") != std::string::npos);

    const std::string forwarded_source =
        "fun values() { return 1, 2, 3 }; fun forward() { return values() }; "
        "var a, b, c = forward(); print(a == 1 and b == 2 and c == 3)";
    assert(run_process(executable, {"-o", output.string(), "-c", forwarded_source}, true).exit_code == 0);
    const ProcessResult forwarded_run = run_process(executable, {output.string()}, true);
    assert(forwarded_run.exit_code == 0 && forwarded_run.output == "true\n");
    const ProcessResult forwarded_listing = run_process(executable, {"-s", output.string()}, true);
    assert(forwarded_listing.exit_code == 0);
    assert(forwarded_listing.output.find("ReturnCall") != std::string::npos);

    const std::string expanded_source =
        "fun values() { return 1, 2, 3 }; print(values()); "
        "var box = {.take: fun(a, b) { return a, b }}; print(box.take(values()))";
    assert(run_process(executable, {"-o", output.string(), "-c", expanded_source}, true).exit_code == 0);
    const ProcessResult expanded_run = run_process(executable, {output.string()}, true);
    assert(expanded_run.exit_code == 0 && expanded_run.output == "1\t2\t3\n1\t2\n");
    const ProcessResult expanded_listing = run_process(executable, {"-s", output.string()}, true);
    assert(expanded_listing.exit_code == 0);
    assert(expanded_listing.output.find("CallValueResults") != std::string::npos);
    assert(expanded_listing.output.find("CallMemberResults") != std::string::npos);

    assert(run_process(executable, {"-o", output.string(), "-c", "print(false ?? 3); print(null ?? 7)"}, true)
               .exit_code == 0);
    const ProcessResult coalesced_run = run_process(executable, {output.string()}, true);
    assert(coalesced_run.exit_code == 0 && coalesced_run.output == "false\n7\n");
    const ProcessResult coalesced_listing = run_process(executable, {"-s", output.string()}, true);
    assert(coalesced_listing.exit_code == 0);
    assert(coalesced_listing.output.find("TestNotNull") != std::string::npos);

    assert(run_process(executable, {"-o", output.string(), "-c", "return 42"}, true).exit_code == 0);
    const std::string import_code = "print(import('" + output.generic_string() + "'))";
    const ProcessResult imported = run_process(executable, {"-c", import_code}, true);
    assert(imported.exit_code == 0 && imported.output == "42\n");

    assert(run_process(executable, {"-o", output.string(), "-c", "print('binary only')"}, true).exit_code == 0);

    std::FILE* file = std::fopen(output.string().c_str(), "r+b");
    assert(file != nullptr);
    assert(std::fseek(file, 24, SEEK_SET) == 0);
    assert(std::fputc('?', file) != EOF);
    assert(std::fclose(file) == 0);
    const ProcessResult corrupted = run_process(executable, {output.string()}, true);
    assert(corrupted.exit_code != 0);
    assert(corrupted.output.find("checksum mismatch") != std::string::npos);

    assert(run_process(executable, {"-o", output.string(), "-c", "print('binary only')"}, true).exit_code == 0);
    file = std::fopen(output.string().c_str(), "r+b");
    assert(file != nullptr);
    assert(std::fseek(file, 12, SEEK_SET) == 0);
    assert(std::fputc(127, file) != EOF);
    assert(std::fclose(file) == 0);
    const ProcessResult incompatible = run_process(executable, {output.string()}, true);
    assert(incompatible.exit_code != 0);
    assert(incompatible.output.find("unsupported version") != std::string::npos);

    assert(run_process(executable, {"-o", output.string(), "-c", "print('binary only')"}, true).exit_code == 0);
    file = std::fopen(output.string().c_str(), "r+b");
    assert(file != nullptr);
    assert(std::fseek(file, 1, SEEK_SET) == 0);
    assert(std::fputc('X', file) != EOF);
    assert(std::fclose(file) == 0);
    const ProcessResult wrong_magic = run_process(executable, {output.string()}, true);
    assert(wrong_magic.exit_code != 0);
    assert(wrong_magic.output.find("wrong magic") != std::string::npos);

    file = std::fopen(output.string().c_str(), "wb");
    assert(file != nullptr);
    assert(std::fputc(0xFF, file) != EOF);
    assert(std::fclose(file) == 0);
    const ProcessResult broken = run_process(executable, {output.string()}, true);
    assert(broken.exit_code != 0);
    assert(broken.output.find("invalid alang bytecode") != std::string::npos);
    std::filesystem::remove(output);
    std::filesystem::remove(source_without_extension);
    std::filesystem::remove(source_with_bytecode_extension);
}

void test_no_debug_info(const std::filesystem::path& executable) {
    const std::filesystem::path source = script_path("bytecode.al");
    const std::filesystem::path output =
        std::filesystem::temp_directory_path() /
        ("alang-no-debug-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".alc");
    assert(run_process(executable, {"-o", output.string(), source.string()}, true).exit_code == 0);
    const auto debug_size = std::filesystem::file_size(output);

    const ProcessResult compiled =
        run_process(executable, {"--no-debug-info", "-o", output.string(), source.string()}, true);
    assert(compiled.exit_code == 0 && compiled.output.empty());
    assert(std::filesystem::file_size(output) < debug_size);

    const ProcessResult expected = run_process(executable, {source.string(), "roundtrip"}, true);
    const ProcessResult direct =
        run_process(executable, {"--no-debug-info", source.string(), "roundtrip"}, true);
    const ProcessResult binary = run_process(executable, {output.string(), "roundtrip"}, true);
    assert(expected.exit_code == 0 && direct.exit_code == 0 && binary.exit_code == 0);
    assert(expected.output == binary.output);
    // The script reads argv[2]; the extra CLI option shifts that position.
    assert(direct.output == "shared module\n42\n" + source.string() + "\n");

    const ProcessResult listing = run_process(executable, {"-s", output.string()}, true);
    assert(listing.exit_code == 0);
    assert(listing.output.find("name=<anonymous>") != std::string::npos);
    assert(listing.output.find("line=0") != std::string::npos);
    assert(listing.output.find("make_adder") == std::string::npos);

    const ProcessResult direct_listing = run_process(executable, {"--no-debug-info", "-s", source.string()}, true);
    assert(direct_listing.exit_code == 0);
    assert(direct_listing.output.find("line=0") != std::string::npos);
    assert(direct_listing.output.find("shared module\n") == std::string::npos);

    const std::string code = "var offset = 40; fun add(value) { return value + offset }; print(add(2))";
    const ProcessResult command = run_process(executable, {"--no-debug-info", "-c", code}, true);
    assert(command.exit_code == 0 && command.output == "42\n");

    const std::filesystem::path error_source = script_path("runtime_error.al");
    const ProcessResult direct_error = run_process(executable, {"--no-debug-info", error_source.string()}, true);
    assert(direct_error.exit_code != 0);
    assert(direct_error.output.find("<unknown>: division by zero") != std::string::npos);
    assert(direct_error.output.find("stack traceback:") != std::string::npos);
    assert(direct_error.output.find(error_source.string()) == std::string::npos);

    assert(run_process(executable, {"--no-debug-info", "-o", output.string(), error_source.string()}, true).exit_code ==
           0);
    const ProcessResult binary_error = run_process(executable, {output.string()}, true);
    assert(binary_error.exit_code != 0);
    assert(binary_error.output.find("<unknown>: division by zero") != std::string::npos);
    assert(binary_error.output.find("stack traceback:") != std::string::npos);

    const ProcessResult rejected = run_process(executable, {"--no-debug-info", output.string()}, true);
    assert(rejected.exit_code != 0);
    assert(rejected.output.find("requires source code") != std::string::npos);
    std::filesystem::remove(output);
}

void test_usage_errors(const std::filesystem::path& executable) {
    ProcessResult result = run_process(executable, {"-c"}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("usage: alang") != std::string::npos);

    result = run_process(executable, {"-s"}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("usage: alang") != std::string::npos);

    result = run_process(executable, {"-d", "-s", "-c", "print('not run')"}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("usage: alang") != std::string::npos);

    for (const char* invalid : {"0", "-1", "abc"}) {
        result = run_process(executable, {"--max-call-depth", invalid, "-c", "return 1"}, true);
        assert(result.exit_code == 2);
        assert(result.output.find("usage: alang") != std::string::npos);
    }
}

void test_call_depth_limit(const std::filesystem::path& executable) {
    const std::string source =
        "fun descend(n) { if (n == 0) { return 7 }; return descend(n - 1) }; print(descend(3))";
    ProcessResult result = run_process(executable, {"--max-call-depth", "4", "-c", source}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("call stack overflow (limit 4)") != std::string::npos);

    result = run_process(executable, {"--max-call-depth", "5", "-c", source}, true);
    assert(result.exit_code == 0);
    assert(result.output == "7\n");

    result = run_process_with_input(executable, {"--max-call-depth", "1"}, "print(1)\n1 + 2\n", true);
    assert(result.exit_code == 0);
    assert(result.output.find("call stack overflow (limit 1)") != std::string::npos);
    assert(result.output.find("3\n") != std::string::npos);
}

void test_repl(const std::filesystem::path& executable) {
    const std::string input = R"(print('side effect')
null
fun no_result() {
}
no_result()
fun many_results() {
    return 7, 8
}
many_results()
1 + 2
var value = 40
value + 2
value += 1
value
fun fib(n) {
    if(n <= 1) {
        return n
    }
    return fib(n - 1) + fib(n - 2)
}
fib(10)
var make = fun(x) {
    return fun(y) {
        return x + y + value
    }
}
var closure = make(1)
closure(1)
class Box {
    fun get(self) {
        return value
    }
}
var box = new Box
box.get()
)";
    const ProcessResult result = run_process_with_input(executable, {}, input, true);
    assert(result.exit_code == 0);
    assert(result.output == "side effect\nnull\n7\n3\n42\n41\n55\n43\n41\n");

    const ProcessResult multiline_call =
        run_process_with_input(executable, {}, "var amount = 40\nprint(\n  amount + 2\n)\n", true);
    assert(multiline_call.exit_code == 0);
    assert(multiline_call.output == "42\n");

    const ProcessResult recovery = run_process_with_input(executable, {}, "var kept = 999\n1 / 0\nkept\n", true);
    assert(recovery.exit_code == 0);
    assert(recovery.output.find("runtime error") != std::string::npos);
    assert(recovery.output.find("division by zero") != std::string::npos);
    assert(recovery.output.find("999\n") != std::string::npos);

    const ProcessResult incomplete = run_process_with_input(executable, {}, "fun unfinished() {\n", true);
    assert(incomplete.exit_code != 0);
    assert(incomplete.output.find("parse error") != std::string::npos);
    assert(incomplete.output.find("reached end of input") != std::string::npos);

    const ProcessResult incomplete_call = run_process_with_input(executable, {}, "print(\n  42\n", true);
    assert(incomplete_call.exit_code != 0);
    assert(incomplete_call.output.find("reached end of input") != std::string::npos);
}

void test_debugger(const std::filesystem::path& executable) {
    const std::filesystem::path script = script_path("debugger.al");
    const std::string commands =
        "b 4\nc\nprint value\np captured\np\np string\nbreak 4\nb 5\nb\ncontinue\np value\np captured\nc\n";
    const ProcessResult result = run_process_with_input(executable, {"-d", script.string()}, commands, true);
    assert(result.exit_code == 0);
    assert(result.output.find("Stopped at " + script.string() + ":1 in chunk") != std::string::npos);
    assert(result.output.find("Breakpoint set at " + script.string() + ":4") != std::string::npos);
    assert(result.output.find("Breakpoint at " + script.string() + ":4 in function 'inner'") != std::string::npos);
    assert(result.output.find("value = 2") != std::string::npos);
    assert(result.output.find("captured = 40") != std::string::npos);
    assert(result.output.find("string = class string") != std::string::npos);
    assert(result.output.find("Breakpoint removed at " + script.string() + ":4") != std::string::npos);
    assert(result.output.find("Breakpoint set at " + script.string() + ":5") != std::string::npos);
    assert(result.output.find("Breakpoint at " + script.string() + ":5 in function 'inner'") != std::string::npos);
    assert(result.output.find("value = 42") != std::string::npos);
    assert(result.output.find("(alangdb) 42\n") != std::string::npos);

    const ProcessResult eof_result = run_process_with_input(executable, {"-d", script.string()}, "", true);
    assert(eof_result.exit_code == 0);
    assert(eof_result.output.find("Stopped at " + script.string() + ":1 in chunk") != std::string::npos);
    assert(eof_result.output.find("\n42\n") != std::string::npos);
}

void test_debugger_steps(const std::filesystem::path& executable) {
    const std::filesystem::path script = script_path("debugger_steps.al");

    ProcessResult result = run_process_with_input(executable, {"-d", script.string()}, "si\nc\n", true);
    assert(result.exit_code == 0);
    assert(occurrence_count(result.output, "Stopped at " + script.string() + ":1 in chunk") == 2);
    assert(result.output.find(":1 in chunk (pc 0)") != std::string::npos);
    assert(result.output.find(":1 in chunk (pc 1)") != std::string::npos);
    assert(result.output.find("41\n") != std::string::npos);

    result = run_process_with_input(executable, {"-d", script.string()}, "b 10\nc\nb 10\nn\np answer\nc\n", true);
    assert(result.exit_code == 0);
    assert(result.output.find("Breakpoint at " + script.string() + ":10 in chunk") != std::string::npos);
    assert(result.output.find("Stopped at " + script.string() + ":11 in chunk") != std::string::npos);
    assert(result.output.find("answer = 41") != std::string::npos);

    result = run_process_with_input(executable, {"-d", script.string()},
        "b 10\nc\nb 10\ns\np value\nf\nn\np answer\nc\n", true);
    assert(result.exit_code == 0);
    assert(result.output.find("Stopped at " + script.string() + ":6 in function 'middle'") != std::string::npos);
    assert(result.output.find("value = 20") != std::string::npos);
    assert(result.output.find("Stopped at " + script.string() + ":10 in chunk") != std::string::npos);
    assert(result.output.find("Stopped at " + script.string() + ":11 in chunk") != std::string::npos);
    assert(result.output.find("answer = 41") != std::string::npos);

    result = run_process_with_input(executable, {"-d", script.string()}, "h\nc\n", true);
    assert(result.exit_code == 0);
    assert(result.output.find("next|n               step over one source line") != std::string::npos);
    assert(result.output.find("stepi|si             execute one bytecode instruction") != std::string::npos);
    assert(result.output.find("step|s               step into a function on this source line") != std::string::npos);
    assert(result.output.find("finish|f             run until the current function returns") != std::string::npos);
}

void test_file_error(const std::filesystem::path& executable) {
    const ProcessResult result = run_process(executable, {script_path("missing.al").string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("cannot open file") != std::string::npos);
}

void test_parse_error(const std::filesystem::path& executable) {
    const ProcessResult result = run_process(executable, {script_path("parse_error.al").string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("parse error") != std::string::npos);
}

void test_compile_error(const std::filesystem::path& executable) {
    const ProcessResult result = run_process(executable, {script_path("compile_error.al").string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("compile error") != std::string::npos);
}

void test_runtime_error(const std::filesystem::path& executable) {
    const std::filesystem::path script = script_path("runtime_error.al");
    const ProcessResult result = run_process(executable, {script.string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("runtime error") != std::string::npos);
    assert(result.output.find("division by zero") != std::string::npos);
    const std::size_t leaf = result.output.find(script.string() + ":2: in function 'leaf'");
    const std::size_t middle = result.output.find(script.string() + ":5: in function 'middle'");
    const std::size_t outer = result.output.find(script.string() + ":8: in function 'outer'");
    const std::size_t chunk = result.output.find(script.string() + ":10: in chunk");
    assert(result.output.find(script.string() + ":2: division by zero") != std::string::npos);
    assert(result.output.find("stack traceback:") != std::string::npos);
    assert(leaf != std::string::npos);
    assert(middle != std::string::npos);
    assert(outer != std::string::npos);
    assert(chunk != std::string::npos);
    assert(leaf < middle);
    assert(middle < outer);
    assert(outer < chunk);
}

void test_os_exit(const std::filesystem::path& executable) {
    const ProcessResult result = run_process(executable, {"-c", "os.exit(23)"}, true);
    assert(result.exit_code == 23);
    assert(result.output.empty());
}

} // namespace

int main(int argc, char* argv[]) {
    assert(argc > 0);
#ifdef _WIN32
    constexpr const char* executable_name = "alang.exe";
#else
    constexpr const char* executable_name = "alang";
#endif
    const std::filesystem::path executable = std::filesystem::absolute(argv[0]).parent_path() / executable_name;
    assert(std::filesystem::is_regular_file(executable));

    test_file(executable);
    test_import(executable);
    test_command(executable);
    test_disassembly(executable);
    test_bytecode_file(executable);
    test_no_debug_info(executable);
    test_usage_errors(executable);
    test_call_depth_limit(executable);
    test_repl(executable);
    test_debugger(executable);
    test_debugger_steps(executable);
    test_file_error(executable);
    test_parse_error(executable);
    test_compile_error(executable);
    test_runtime_error(executable);
    test_os_exit(executable);
    return 0;
}
