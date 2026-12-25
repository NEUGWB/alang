#include "alang/loader.h"
#include "alang/vm.h"

#include "alang/compiler.h"
#include "alang/slot_buffer_object.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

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

std::string normalized_directory(std::string_view directory) {
    if (directory.empty() || directory.find('\0') != std::string_view::npos) {
        throw std::invalid_argument("import directory must be a nonempty path without null bytes");
    }
    return std::filesystem::weakly_canonical(std::filesystem::absolute(std::filesystem::path(directory))).string();
}

std::filesystem::path executable_directory() {
#if defined(_WIN32)
    std::wstring buffer(260, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            return std::filesystem::path(buffer).parent_path();
        }
        if (buffer.size() >= 32768) {
            return {};
        }
        buffer.resize(buffer.size() * 2);
    }
#elif defined(__linux__)
    std::error_code error;
    const std::filesystem::path executable = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path{} : executable.parent_path();
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        return {};
    }
    return std::filesystem::weakly_canonical(std::filesystem::path(buffer.c_str())).parent_path();
#else
    return {};
#endif
}

bool explicit_relative_path(const std::filesystem::path& path) {
    if (path.empty()) {
        return false;
    }
    const std::filesystem::path first = *path.begin();
    if (first == "." || first == "..") {
        return true;
    }
    return std::find(path.begin(), path.end(), std::filesystem::path("..")) != path.end();
}

// Nested script imports re-enter VM::import_module. Keep the in-progress paths
// in its C++ call chain; only this pointer, not a growing container, persists.
struct LoadingModule;
thread_local const LoadingModule* current_loading_module = nullptr;

struct LoadingModule {
    const VM* owner;
    const std::string* path;
    const LoadingModule* previous;

    LoadingModule(const VM& owner, const std::string& path) noexcept
        : owner(&owner), path(&path), previous(current_loading_module) {
        current_loading_module = this;
    }

    ~LoadingModule() {
        assert(current_loading_module == this);
        current_loading_module = previous;
    }

    LoadingModule(const LoadingModule&) = delete;
    LoadingModule& operator=(const LoadingModule&) = delete;
};

const LoadingModule* find_loading_module(const VM& owner, std::string_view path) noexcept {
    for (const LoadingModule* module = current_loading_module; module != nullptr; module = module->previous) {
        if (module->owner == &owner && std::string_view(*module->path) == path) {
            return module;
        }
    }
    return nullptr;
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

int builtin_import(VM& vm) {
    std::string request;
    if (!source_argument(vm, IMPORT_GLOBAL_NAME, request)) {
        return 0;
    }

    int result_count = 0;
    if (!vm.import_module(request, result_count)) {
        return 0;
    }
    return result_count;
}

} // namespace

void register_loaders(VM& vm) {
    const std::filesystem::path directory = executable_directory();
    if (!directory.empty()) {
        vm.set_standard_module_directory((directory / "modules").string());
    }
    vm.define_global(LOADFILE_GLOBAL_NAME, vm.make_c_function(builtin_loadfile, 1));
    vm.define_global(IMPORT_GLOBAL_NAME, vm.make_c_function(builtin_import, 1));
}

void VM::add_import_directory(std::string_view directory) {
    std::string normalized = normalized_directory(directory);
    for (const StringValue& existing : import_directories) {
        if (existing.view() == normalized) {
            return;
        }
    }
    import_directories.push_back(make_string_value(normalized));
}

void VM::set_standard_module_directory(std::string_view directory) {
    standard_module_directory = directory.empty() ? std::string{} : normalized_directory(directory);
}

bool VM::import_module(std::string_view request, int& result_count) {
    Thread& thread = *current_thread();
    Stack& stack = thread.stack;
    const int saved_top = stack.size();
    result_count = 0;
    if (request.find('\0') != std::string_view::npos) {
        loader_error(*this, IMPORT_GLOBAL_NAME, "file name contains a null byte");
        return false;
    }

    std::string path;
    try {
        const std::filesystem::path requested(request);
        if (requested.empty()) {
            loader_error(*this, IMPORT_GLOBAL_NAME, "module path must not be empty");
            return false;
        }
        if (!requested.is_absolute() && requested.has_root_path()) {
            loader_error(*this, IMPORT_GLOBAL_NAME, "module path must not be drive-relative");
            return false;
        }

        std::filesystem::path caller_directory;
        for (std::size_t i = thread.call_stack.size(); i > 1; --i) {
            const ClosureObject* caller = thread.call_stack[i - 2].closure;
            if (caller == nullptr || !caller->is_bytecode()) {
                continue;
            }
            const std::string_view source = caller->unit->source_name;
            const std::filesystem::path source_path(source);
            if (source_path.is_absolute()) {
                caller_directory = source_path.parent_path();
            }
            break;
        }

        if (requested.is_absolute()) {
            path = std::filesystem::weakly_canonical(requested).string();
        } else if (explicit_relative_path(requested)) {
            if (caller_directory.empty()) {
                loader_error(*this, IMPORT_GLOBAL_NAME, "explicit relative path requires a file-backed caller");
                return false;
            }
            path = std::filesystem::weakly_canonical(caller_directory / requested).string();
        } else {
            const auto try_directory = [&](const std::filesystem::path& directory) {
                if (directory.empty()) {
                    return false;
                }
                const std::string candidate = std::filesystem::weakly_canonical(directory / requested).string();
                if (imported_modules.find(candidate) == nullptr &&
                    find_loading_module(*this, candidate) == nullptr &&
                    !std::filesystem::is_regular_file(candidate)) {
                    return false;
                }
                path = candidate;
                return true;
            };
            bool found = try_directory(caller_directory);
            for (const StringValue& directory : import_directories) {
                if (found) {
                    break;
                }
                found = try_directory(std::filesystem::path(directory.view()));
            }
            if (!found) {
                found = try_directory(standard_module_directory);
            }
            if (!found) {
                loader_error(*this, IMPORT_GLOBAL_NAME, "module '" + std::string(request) + "' not found in import paths");
                return false;
            }
        }
    } catch (const std::filesystem::filesystem_error& error) {
        loader_error(*this, IMPORT_GLOBAL_NAME, error.what());
        return false;
    }

    const ValueMapEntry* cached = imported_modules.find(path);
    if (cached != nullptr) {
        const SlotBufferObject<Value>* results = cached->second.is_null()
                                                     ? nullptr
                                                     : static_cast<SlotBufferObject<Value>*>(cached->second.as_object());
        result_count = results == nullptr ? 0 : static_cast<int>(results->size);
        for (int i = 0; i < result_count; ++i) {
            stack.set_local(i, results->data()[i]);
        }
        return true;
    }
    const LoadingModule* cycle = find_loading_module(*this, path);
    if (cycle != nullptr) {
        std::string chain = path;
        for (const LoadingModule* module = current_loading_module; module != nullptr; module = module->previous) {
            if (module->owner != this) {
                continue;
            }
            chain.insert(0, " -> ");
            chain.insert(0, *module->path);
            if (module == cycle) {
                break;
            }
        }
        loader_error(*this, IMPORT_GLOBAL_NAME, "circular import: " + chain);
        return false;
    }

    LoadingModule loading(*this, path);

    try {
        const int chunk = loadfile(path);
        if (!call_from_c_function(chunk, 0, result_count)) {
            stack.truncate(saved_top);
            return false;
        }
        SlotBufferObject<Value>* results = nullptr;
        if (result_count != 0) {
            results = allocate_extra<SlotBufferObject<Value>>(
                SlotBufferObject<Value>::extra_size(static_cast<std::size_t>(result_count)),
                static_cast<std::size_t>(result_count));
            for (int i = 0; i < result_count; ++i) {
                results->push_back(stack.at(chunk + i));
            }
        }
        auto results_root = gc.root(results);
        const StringValue cache_path = make_string_value(path);
        imported_modules.set(cache_path.as_value(),
            results == nullptr ? Value::null() : Value::from_gc_object(results));
        stack.truncate(saved_top);
        for (int i = 0; i < result_count; ++i) {
            stack.set_local(i, results->data()[i]);
        }
        return true;
    } catch (const ParseError& error) {
        loader_error(*this, IMPORT_GLOBAL_NAME, std::string("parse error: ") + error.what());
    } catch (const CompileError& error) {
        loader_error(*this, IMPORT_GLOBAL_NAME, std::string("compile error: ") + error.what());
    } catch (const std::runtime_error& error) {
        loader_error(*this, IMPORT_GLOBAL_NAME, error.what());
    }
    stack.truncate(saved_top);
    return false;
}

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
