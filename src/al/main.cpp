#include "alang/array.h"
#include "alang/compiler.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

std::string read_file(const char* filename) {
    std::ifstream input(filename, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot open file '" + std::string(filename) + "'");
    }
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int run_source(std::string_view source) {
    alang::VM vm;
    alang::register_array(vm);
    alang::Compiler compiler(vm);
    const int chunk = compiler.compile(alang::Parser(source).parse_program());
    if (!vm.call(chunk)) {
        std::cerr << "al: runtime error: " << vm.error << '\n';
        return 1;
    }
    return 0;
}

void print_usage() {
    std::cerr << "usage: al <file>\n"
                 "       al -c <code>\n";
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        if (argc == 2 && std::string_view(argv[1]) != "-c") {
            const std::string source = read_file(argv[1]);
            return run_source(source);
        }
        if (argc == 3 && std::string_view(argv[1]) == "-c") {
            return run_source(argv[2]);
        }
        print_usage();
        return 2;
    } catch (const alang::ParseError& error) {
        std::cerr << "al: parse error: " << error.what() << '\n';
    } catch (const alang::CompileError& error) {
        std::cerr << "al: compile error: " << error.what() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "al: " << error.what() << '\n';
    }
    return 1;
}
