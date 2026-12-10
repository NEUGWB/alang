#include "alang/loader.h"

#include "alang/compiler.h"

#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace alang {
namespace {

void loader_error(VM& vm, std::string_view function, std::string_view message) {
    vm.error = "ip=" + std::to_string(vm.ip) + ": " + std::string(function) + ": " + std::string(message);
}

bool source_argument(VM& vm, std::string_view function, std::string& result) {
    if (vm.argument_count == 0 || !vm.stack.local(0).is_string()) {
        loader_error(vm, function, "first argument must be string");
        return false;
    }
    result = vm.stack.local(0).as_string_view();
    return true;
}

int execute_source(VM& vm, std::string_view function, std::string_view source) {
    std::vector<Value> arguments;
    arguments.reserve(vm.argument_count > 0 ? vm.argument_count - 1 : 0);
    for (std::size_t i = 1; i < vm.argument_count; ++i) {
        arguments.push_back(vm.stack.local(static_cast<int>(i)));
    }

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

    for (const Value& argument : arguments) {
        vm.stack.push(argument);
    }

    int result_count = 0;
    if (!vm.call_from_c_function(chunk, static_cast<int>(arguments.size()), result_count)) {
        return 0;
    }

    std::vector<Value> results;
    results.reserve(static_cast<std::size_t>(result_count));
    for (int i = 0; i < result_count; ++i) {
        results.push_back(vm.stack.at(chunk + i));
    }
    vm.stack.truncate(chunk);
    for (int i = 0; i < result_count; ++i) {
        vm.stack.set_local(i, results[static_cast<std::size_t>(i)]);
    }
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
