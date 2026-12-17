#include "test_aux.h"

#include "alang/loader.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace alang::test {
namespace {

std::filesystem::path script_path(std::string_view filename) {
    return std::filesystem::path(__FILE__).parent_path() / "scripts" / std::filesystem::path(filename);
}

} // namespace

std::string read_script(std::string_view filename) {
    const std::filesystem::path path = script_path(filename);
    const std::string native_path = path.string();
    std::FILE* input = std::fopen(native_path.c_str(), "rb");
    if (input == nullptr) {
        throw std::runtime_error("cannot open test script: " + path.string());
    }
    std::string result;
    std::array<char, 4096> buffer{};
    for (;;) {
        const std::size_t count = std::fread(buffer.data(), 1, buffer.size(), input);
        result.append(buffer.data(), count);
        if (count != buffer.size()) {
            if (std::ferror(input) != 0) {
                std::fclose(input);
                throw std::runtime_error("cannot read test script: " + path.string());
            }
            break;
        }
    }
    if (std::fclose(input) != 0) {
        throw std::runtime_error("cannot close test script: " + path.string());
    }
    return result;
}

int loadfile(Compiler& compiler, std::string_view filename) {
    const std::filesystem::path path = script_path(filename);
    const std::string source = read_script(filename);
    return compiler.compile(Parser(source).parse_program(), path.string());
}

bool dofile(VM& vm, std::string_view filename) { return aux::dofile(vm, script_path(filename).string()); }

} // namespace alang::test
