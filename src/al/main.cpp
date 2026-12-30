#include "al/repl.h"

#include "alang/compiler.h"
#include "alang/bytecode_file.h"
#include "alang/debug.h"
#include "alang/vm.h"
#include "stdlib/stdlib.h"

#include <charconv>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

int run_chunk(alang::VM& vm, int chunk, int argument_count, char* arguments[], bool show_bytecode, bool debug_enabled,
    std::string_view output_file) {
    if (!output_file.empty()) {
        vm.save_bytecode_file(chunk, output_file);
        return 0;
    }
    if (show_bytecode) {
        alang::dump_bytecode(*vm.current_thread()->stack.at(chunk).as_closure()->unit);
        return 0;
    }
    for (int i = 0; i < argument_count; ++i) {
        vm.current_thread()->stack.push(vm.make_string(arguments[i]));
    }
    alang::Debugger debugger;
    if (debug_enabled) {
        debugger.attach(*vm.current_thread());
    }
    if (!vm.call(chunk, argument_count)) {
        const std::string trace = vm.current_thread()->error.get()->trace_text();
        std::fprintf(stderr, "alang: runtime error: %s\n", trace.c_str());
        return 1;
    }
    return 0;
}

int run_string(std::string_view source, int argument_count, char* arguments[], bool show_bytecode, bool debug_enabled,
    bool include_debug_info, std::string_view output_file, std::size_t call_depth_limit) {
    alang::VM vm;
    vm.set_call_depth_limit(call_depth_limit);
    alang::register_standard_library(vm);
    return run_chunk(
        vm, vm.loadstring(source, {}, include_debug_info), argument_count, arguments, show_bytecode, debug_enabled, output_file);
}

int run_file(std::string_view filename, int argument_count, char* arguments[], bool show_bytecode, bool debug_enabled,
    bool include_debug_info, std::string_view output_file, std::size_t call_depth_limit) {
    alang::VM vm;
    vm.set_call_depth_limit(call_depth_limit);
    alang::register_standard_library(vm);
    const bool bytecode = alang::is_bytecode_file(filename);
    if (bytecode && !output_file.empty()) {
        throw std::invalid_argument("-o requires a source file, not a bytecode file");
    }
    if (bytecode && !include_debug_info) {
        throw std::invalid_argument("--no-debug-info requires source code, not a bytecode file");
    }
    if (!output_file.empty() &&
        std::filesystem::weakly_canonical(std::filesystem::absolute(std::filesystem::path(filename))) ==
            std::filesystem::weakly_canonical(std::filesystem::absolute(std::filesystem::path(output_file)))) {
        throw std::invalid_argument("bytecode output must not overwrite the source file");
    }
    const int chunk = vm.loadfile(filename, include_debug_info);
    return run_chunk(vm, chunk, argument_count, arguments, show_bytecode, debug_enabled, output_file);
}

void print_usage() {
    std::fputs("usage: alang\n"
               "       alang [--max-call-depth N]\n"
               "       alang [--max-call-depth N] [--no-debug-info] [-d | -s] <file> [arguments...]\n"
               "       alang [--max-call-depth N] [--no-debug-info] [-d | -s] -c <code> [arguments...]\n"
               "       alang [--max-call-depth N] [--no-debug-info] -o <output.alc> <source.al>\n"
               "       alang [--max-call-depth N] [--no-debug-info] -o <output.alc> -c <code>\n",
        stderr);
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        if (argc == 1) {
            return alang::cli::run_repl(alang::VM::DEFAULT_CALL_DEPTH_LIMIT);
        }
        int source_index = 1;
        bool show_bytecode = false;
        bool debug_enabled = false;
        bool include_debug_info = true;
        std::size_t call_depth_limit = alang::VM::DEFAULT_CALL_DEPTH_LIMIT;
        bool limit_specified = false;
        std::string_view output_file;
        while (source_index < argc) {
            const std::string_view option(argv[source_index]);
            if (option == "-s") {
                show_bytecode = true;
            } else if (option == "-d") {
                debug_enabled = true;
            } else if (option == "--no-debug-info") {
                include_debug_info = false;
            } else if (option == "--max-call-depth") {
                if (limit_specified || ++source_index >= argc) {
                    print_usage();
                    return 2;
                }
                const std::string_view value(argv[source_index]);
                const auto parsed = std::from_chars(value.data(), value.data() + value.size(), call_depth_limit);
                if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
                    call_depth_limit == 0 || call_depth_limit > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
                    print_usage();
                    return 2;
                }
                limit_specified = true;
            } else if (option == "-o") {
                if (!output_file.empty() || ++source_index >= argc || argv[source_index][0] == '\0') {
                    print_usage();
                    return 2;
                }
                output_file = argv[source_index];
            } else {
                break;
            }
            ++source_index;
        }
        if (source_index >= argc && limit_specified && !show_bytecode && !debug_enabled && include_debug_info &&
            output_file.empty()) {
            return alang::cli::run_repl(call_depth_limit);
        }
        if (source_index >= argc || (show_bytecode && debug_enabled) ||
            (!output_file.empty() && (show_bytecode || debug_enabled))) {
            print_usage();
            return 2;
        }
        if (std::string_view(argv[source_index]) == "-c") {
            if (source_index + 1 >= argc) {
                print_usage();
                return 2;
            }
            return run_string(
                argv[source_index + 1], argc, argv, show_bytecode, debug_enabled, include_debug_info, output_file,
                call_depth_limit);
        }
        return run_file(
            argv[source_index], argc, argv, show_bytecode, debug_enabled, include_debug_info, output_file, call_depth_limit);
    } catch (const alang::ParseError& error) {
        std::fprintf(stderr, "alang: parse error: %s\n", error.what());
    } catch (const alang::CompileError& error) {
        std::fprintf(stderr, "alang: compile error: %s\n", error.what());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "alang: %s\n", error.what());
    }
    return 1;
}
