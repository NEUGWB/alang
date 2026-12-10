#include "test_aux.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace alang::test {
namespace {

std::filesystem::path script_path(std::string_view filename) {
    return std::filesystem::path(__FILE__).parent_path() / "scripts" / std::filesystem::path(filename);
}

} // namespace

std::string read_script(std::string_view filename) {
    const std::filesystem::path path = script_path(filename);
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot open test script: " + path.string());
    }
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int loadfile(Compiler& compiler, std::string_view filename) {
    const std::string source = read_script(filename);
    return compiler.compile(Parser(source).parse_program());
}

bool dofile(VM& vm, Compiler& compiler, std::string_view filename) { return vm.call(loadfile(compiler, filename)); }

bool dofile(VM& vm, std::string_view filename) {
    Compiler compiler(vm);
    return dofile(vm, compiler, filename);
}

} // namespace alang::test
