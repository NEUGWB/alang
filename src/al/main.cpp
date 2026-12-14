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

int run_source(std::string_view source, int argument_count, char* arguments[], bool show_bytecode) {
    alang::VM vm;
    alang::register_array(vm);
    alang::Compiler compiler(vm);
    const int chunk = compiler.compile(alang::Parser(source).parse_program());
    if (show_bytecode) {
        alang::dump_bytecode(*vm.current_thread()->stack.at(chunk).as_closure()->unit);
        return 0;
    }
    for (int i = 0; i < argument_count; ++i) {
        vm.current_thread()->stack.push(vm.make_string(arguments[i]));
    }
    if (!vm.call(chunk, argument_count)) {
        std::cerr << "alang: runtime error: " << vm.current_thread()->error.view() << '\n';
        return 1;
    }
    return 0;
}

void print_usage() {
    std::cerr << "usage: alang [-s] <file> [arguments...]\n"
                 "       alang [-s] -c <code> [arguments...]\n";
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        int source_index = 1;
        bool show_bytecode = false;
        if (source_index < argc && std::string_view(argv[source_index]) == "-s") {
            show_bytecode = true;
            ++source_index;
        }
        if (source_index >= argc) {
            print_usage();
            return 2;
        }
        if (std::string_view(argv[source_index]) == "-c") {
            if (source_index + 1 >= argc) {
                print_usage();
                return 2;
            }
            return run_source(argv[source_index + 1], argc, argv, show_bytecode);
        }
        const std::string source = read_file(argv[source_index]);
        return run_source(source, argc, argv, show_bytecode);
    } catch (const alang::ParseError& error) {
        std::cerr << "alang: parse error: " << error.what() << '\n';
    } catch (const alang::CompileError& error) {
        std::cerr << "alang: compile error: " << error.what() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "alang: " << error.what() << '\n';
    }
    return 1;
}
