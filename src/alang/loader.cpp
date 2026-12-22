#include "alang/loader.h"
#include "alang/vm.h"

#include "alang/compiler.h"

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
    if (thread.argument_count() == 0 || !thread.stack.local(0).is_string()) {
        loader_error(vm, function, "first argument must be string");
        return false;
    }
    result = thread.stack.local(0).as_string_view();
    return true;
}

int builtin_loadfile(VM& vm) {
    std::string filename;
    if (!source_argument(vm, LOADFILE_GLOBAL_NAME, filename)) {
        return 0;
    }

    try {
        Thread& thread = *vm.current_thread();
        const int chunk = vm.loadfile(filename);
        thread.stack.set_local(0, thread.stack.at(chunk));
        return 1;
    } catch (const ParseError& error) {
        loader_error(vm, LOADFILE_GLOBAL_NAME, std::string("parse error: ") + error.what());
    } catch (const CompileError& error) {
        loader_error(vm, LOADFILE_GLOBAL_NAME, std::string("compile error: ") + error.what());
    } catch (const std::runtime_error& error) {
        loader_error(vm, LOADFILE_GLOBAL_NAME, error.what());
    }
    return 0;
}

} // namespace

void register_loaders(VM& vm) { vm.define_global(LOADFILE_GLOBAL_NAME, vm.make_c_function(builtin_loadfile, 1)); }

namespace aux {

bool dostring(VM& vm, std::string_view source) {
    Thread& thread = *vm.current_thread();
    const int stack_size = thread.stack.size();
    try {
        const int chunk = vm.loadstring(source);
        if (vm.call(chunk)) {
            return true;
        }
    } catch (const ParseError& error) {
        thread.set_error(std::string("parse error: ") + error.what());
    } catch (const CompileError& error) {
        thread.set_error(std::string("compile error: ") + error.what());
    }
    thread.stack.truncate(stack_size);
    return false;
}

bool dofile(VM& vm, std::string_view filename) {
    Thread& thread = *vm.current_thread();
    const int stack_size = thread.stack.size();
    try {
        const int chunk = vm.loadfile(filename);
        if (vm.call(chunk)) {
            return true;
        }
    } catch (const ParseError& error) {
        thread.set_error(std::string("parse error: ") + error.what());
    } catch (const CompileError& error) {
        thread.set_error(std::string("compile error: ") + error.what());
    } catch (const std::runtime_error& error) {
        thread.set_error(error.what());
    }
    thread.stack.truncate(stack_size);
    return false;
}

} // namespace aux

} // namespace alang
