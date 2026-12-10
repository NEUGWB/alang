#include "subprocess.h"

#include <cassert>
#include <filesystem>
#include <string>
#include <vector>

using alang::test::ProcessResult;
using alang::test::run_process;

namespace {

std::filesystem::path script_path(const char* filename) {
    return std::filesystem::path(__FILE__).parent_path() / "scripts" / "cli" / filename;
}

void test_file(const std::filesystem::path& al) {
    const ProcessResult result = run_process(al, {script_path("file.al").string()});
    assert(result.exit_code == 0);
    assert(result.output == "file mode\n3\n");
}

void test_command(const std::filesystem::path& al) {
    const ProcessResult result = run_process(al, {"-c", "print('command mode')"});
    assert(result.exit_code == 0);
    assert(result.output == "command mode\n");
}

void test_usage_errors(const std::filesystem::path& al) {
    ProcessResult result = run_process(al, {}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("usage: al <file>") != std::string::npos);

    result = run_process(al, {"-c"}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("usage: al <file>") != std::string::npos);
}

void test_file_error(const std::filesystem::path& al) {
    const ProcessResult result = run_process(al, {script_path("missing.al").string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("cannot open file") != std::string::npos);
}

void test_parse_error(const std::filesystem::path& al) {
    const ProcessResult result = run_process(al, {script_path("parse_error.al").string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("parse error") != std::string::npos);
}

void test_compile_error(const std::filesystem::path& al) {
    const ProcessResult result = run_process(al, {script_path("compile_error.al").string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("compile error") != std::string::npos);
}

void test_runtime_error(const std::filesystem::path& al) {
    const ProcessResult result = run_process(al, {script_path("runtime_error.al").string()}, true);
    assert(result.exit_code != 0);
    assert(result.output.find("runtime error") != std::string::npos);
    assert(result.output.find("division by zero") != std::string::npos);
}

} // namespace

int main(int argc, char* argv[]) {
    assert(argc > 0);
#ifdef _WIN32
    constexpr const char* executable_name = "al.exe";
#else
    constexpr const char* executable_name = "al";
#endif
    const std::filesystem::path al = std::filesystem::absolute(argv[0]).parent_path() / executable_name;
    assert(std::filesystem::is_regular_file(al));

    test_file(al);
    test_command(al);
    test_usage_errors(al);
    test_file_error(al);
    test_parse_error(al);
    test_compile_error(al);
    test_runtime_error(al);
    return 0;
}
