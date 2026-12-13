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

int run_source(std::string_view source, int argument_count, char* arguments[]) {
    alang::VM vm;
    alang::register_array(vm);
    alang::Compiler compiler(vm);
    const int chunk = compiler.compile(alang::Parser(source).parse_program());
    for (int i = 0; i < argument_count; ++i) {
        vm.current_thread()->stack.push(vm.make_string(arguments[i]));
    }
    if (!vm.call(chunk, argument_count)) {
        std::cerr << "al: runtime error: " << vm.current_thread()->error.view() << '\n';
        return 1;
    }
    return 0;
}

void print_usage() {
    std::cerr << "usage: al <file> [arguments...]\n"
                 "       al -c <code> [arguments...]\n";
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        if (argc >= 2 && std::string_view(argv[1]) != "-c") {
            const std::string source = read_file(argv[1]);
            return run_source(source, argc, argv);
        }
        if (argc >= 3 && std::string_view(argv[1]) == "-c") {
            return run_source(argv[2], argc, argv);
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
