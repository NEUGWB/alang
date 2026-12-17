#include "alang/compiler.h"
#include "stdlib/stdlib.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

int run_chunk(alang::VM& vm, int chunk, int argument_count, char* arguments[], bool show_bytecode) {
    if (show_bytecode) {
        alang::dump_bytecode(*vm.current_thread()->stack.at(chunk).as_closure()->unit);
        return 0;
    }
    for (int i = 0; i < argument_count; ++i) {
        vm.current_thread()->stack.push(vm.make_string(arguments[i]));
    }
    if (!vm.call(chunk, argument_count)) {
        const std::string trace = vm.current_thread()->error.get()->trace_text();
        std::fprintf(stderr, "alang: runtime error: %s\n", trace.c_str());
        return 1;
    }
    return 0;
}

int run_string(std::string_view source, int argument_count, char* arguments[], bool show_bytecode) {
    alang::VM vm;
    alang::register_standard_library(vm);
    return run_chunk(vm, vm.loadstring(source), argument_count, arguments, show_bytecode);
}

int run_file(std::string_view filename, int argument_count, char* arguments[], bool show_bytecode) {
    alang::VM vm;
    alang::register_standard_library(vm);
    return run_chunk(vm, vm.loadfile(filename), argument_count, arguments, show_bytecode);
}

void print_usage() {
    std::fputs("usage: alang [-s] <file> [arguments...]\n"
               "       alang [-s] -c <code> [arguments...]\n",
        stderr);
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
            return run_string(argv[source_index + 1], argc, argv, show_bytecode);
        }
        return run_file(argv[source_index], argc, argv, show_bytecode);
    } catch (const alang::ParseError& error) {
        std::fprintf(stderr, "alang: parse error: %s\n", error.what());
    } catch (const alang::CompileError& error) {
        std::fprintf(stderr, "alang: compile error: %s\n", error.what());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "alang: %s\n", error.what());
    }
    return 1;
}
