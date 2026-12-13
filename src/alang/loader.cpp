#include "alang/loader.h"

#include "alang/compiler.h"

#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace alang {
namespace {

void loader_error(VM& vm, std::string_view function, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + std::string(function) + ": " + std::string(message));
}

bool source_argument(VM& vm, std::string_view function, std::string& result) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count == 0 || !thread.stack.local(0).is_string()) {
        loader_error(vm, function, "first argument must be string");
        return false;
    }
    result = thread.stack.local(0).as_string_view();
    return true;
}

int execute_source(VM& vm, std::string_view function, std::string_view source) {
    Thread& thread = *vm.current_thread();
    const int argument_count = static_cast<int>(thread.argument_count > 0 ? thread.argument_count - 1 : 0);

    int chunk = 0;
    try {
        Compiler compiler(vm);
        chunk = compiler.compile(Parser(source).parse_program());
    } catch (const ParseError& error) {
        loader_error(vm, function, std::string("parse error: ") + error.what());
        return 0;
    } catch (const CompileError& error) {
        loader_error(vm, function, std::string("compile error: ") + error.what());
        return 0;
    }

    for (int i = 0; i < argument_count; ++i) {
        const Value argument = thread.stack.local(i + 1);
        thread.stack.push(argument);
    }

    int result_count = 0;
    if (!vm.call_from_c_function(chunk, argument_count, result_count)) {
        return 0;
    }

    for (int i = 0; i < result_count; ++i) {
        thread.stack.set_local(i, thread.stack.at(chunk + i));
    }
    thread.stack.truncate(thread.stack.fp + result_count);
    return result_count;
}

int builtin_dostring(VM& vm) {
    std::string source;
    if (!source_argument(vm, DOSTRING_GLOBAL_NAME, source)) {
        return 0;
    }
    return execute_source(vm, DOSTRING_GLOBAL_NAME, source);
}

int builtin_dofile(VM& vm) {
    std::string filename;
    if (!source_argument(vm, DOFILE_GLOBAL_NAME, filename)) {
        return 0;
    }

    std::ifstream input(filename, std::ios::binary);
    if (!input) {
        loader_error(vm, DOFILE_GLOBAL_NAME, "cannot open file '" + filename + "'");
        return 0;
    }
    const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    return execute_source(vm, DOFILE_GLOBAL_NAME, source);
}

} // namespace

void register_loaders(VM& vm) {
    vm.define_global(DOSTRING_GLOBAL_NAME, vm.make_c_function(builtin_dostring, 1));
    vm.define_global(DOFILE_GLOBAL_NAME, vm.make_c_function(builtin_dofile, 1));
}

} // namespace alang
