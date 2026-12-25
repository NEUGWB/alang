#include "stdlib/os.h"

#include "alang/native.h"
#include "alang/slot_buffer_object.h"
#include "alang/vm.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace alang {
namespace {

struct DirectoryEntriesObject final : ObjectInstance {
    SlotBufferObject<Value>* entries{nullptr};

    explicit DirectoryEntriesObject(ClassObject* source) : ObjectInstance(source) {}

    void trace(GarbageCollector& collector) override {
        ObjectInstance::trace(collector);
        collector.mark(entries);
    }

    void append(VM& vm, StringValue entry) {
        auto owner_root = vm.gc.root(this);
        auto entry_root = vm.gc.root(entry.as_value());
        if (entries == nullptr || entries->size == entries->capacity) {
            const std::size_t previous_capacity = entries == nullptr ? 0 : entries->capacity;
            const std::size_t next_capacity = previous_capacity == 0 ? 16 : previous_capacity * 2;
            if (next_capacity <= previous_capacity) {
                throw std::bad_array_new_length();
            }
            auto* replacement = vm.allocate_extra<SlotBufferObject<Value>>(
                SlotBufferObject<Value>::extra_size(next_capacity), next_capacity);
            if (entries != nullptr) {
                for (std::size_t index = 0; index < entries->size; ++index) {
                    replacement->push_back(entries->data()[index]);
                }
            }
            SlotBufferObject<Value>* previous = entries;
            entries = replacement;
            vm.gc.release_linked(previous);
        }
        entries->push_back(entry.as_value());
    }
};

void os_runtime_error(VM& vm, const char* function, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": os." + function + ": " + std::string(message));
}

bool expect_arguments(VM& vm, const char* function, std::size_t expected) {
    if (vm.current_thread()->argument_count() == expected) {
        return true;
    }
    os_runtime_error(vm, function,
        "expects " + std::to_string(expected) + (expected == 1 ? " argument" : " arguments"));
    return false;
}

bool string_argument(VM& vm, const char* function, int index, std::string& result) {
    const Value& value = vm.current_thread()->stack.local(index);
    if (!value.is_string()) {
        os_runtime_error(vm, function, "argument " + std::to_string(index + 1) + " must be string");
        return false;
    }
    const std::string_view string = value.as_string_view();
    if (string.find('\0') != std::string_view::npos) {
        os_runtime_error(vm, function, "argument " + std::to_string(index + 1) + " contains a null byte");
        return false;
    }
    result.assign(string.data(), string.size());
    return true;
}

bool path_argument(VM& vm, const char* function, int index, std::filesystem::path& result) {
    std::string string;
    if (!string_argument(vm, function, index, string)) {
        return false;
    }
    result = std::filesystem::u8path(string);
    return true;
}

void filesystem_error(VM& vm, const char* function, std::string_view action, const std::error_code& error) {
    std::string message(action);
    if (error) {
        message += ": ";
        message += error.message();
    }
    os_runtime_error(vm, function, message);
}

int builtin_os_exit(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() > 1) {
        os_runtime_error(vm, "exit", "expects zero or 1 argument");
        return 0;
    }
    std::int64_t code = 0;
    if (thread.argument_count() == 1) {
        const Value& value = thread.stack.local(0);
        if (!value.is_int()) {
            os_runtime_error(vm, "exit", "code must be int");
            return 0;
        }
        code = value.as_int();
        if (code < std::numeric_limits<int>::min() || code > std::numeric_limits<int>::max()) {
            os_runtime_error(vm, "exit", "code is out of range");
            return 0;
        }
    }
    std::exit(static_cast<int>(code));
}

int system_exit_code(int status) noexcept {
#ifdef _WIN32
    return status;
#else
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return status;
#endif
}

int builtin_os_exec(VM& vm) {
    if (!expect_arguments(vm, "exec", 1)) {
        return 0;
    }
    std::string command;
    if (!string_argument(vm, "exec", 0, command)) {
        return 0;
    }
    const int status = std::system(command.c_str());
    if (status == -1) {
        os_runtime_error(vm, "exec", "cannot start command processor");
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(static_cast<std::int64_t>(system_exit_code(status))));
    return 1;
}

int builtin_os_getenv(VM& vm) {
    if (!expect_arguments(vm, "getenv", 1)) {
        return 0;
    }
    std::string name;
    if (!string_argument(vm, "getenv", 0, name)) {
        return 0;
    }
    const char* value = std::getenv(name.c_str());
    vm.current_thread()->stack.set_local(0, value == nullptr ? Value::null() : vm.make_string(value));
    return 1;
}

int builtin_os_cwd(VM& vm) {
    if (!expect_arguments(vm, "cwd", 0)) {
        return 0;
    }
    std::error_code error;
    const std::filesystem::path path = std::filesystem::current_path(error);
    if (error) {
        filesystem_error(vm, "cwd", "cannot get current directory", error);
        return 0;
    }
    vm.current_thread()->stack.set_local(0, vm.make_string(path.u8string()));
    return 1;
}

int builtin_os_exists(VM& vm) {
    if (!expect_arguments(vm, "exists", 1)) {
        return 0;
    }
    std::filesystem::path path;
    if (!path_argument(vm, "exists", 0, path)) {
        return 0;
    }
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (error) {
        filesystem_error(vm, "exists", "cannot inspect path", error);
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(exists));
    return 1;
}

int builtin_os_stat_predicate(VM& vm) {
    ClosureObject* closure = vm.current_thread()->current_closure();
    assert(closure != nullptr && closure->upvalue_count == 1);
    const Value& result = vm.read_upvalue(*closure->upvalues[0]);
    assert(result.is_bool());
    vm.current_thread()->stack.set_local(0, result);
    return 1;
}

int builtin_os_stat(VM& vm) {
    if (!expect_arguments(vm, "stat", 1)) {
        return 0;
    }
    std::filesystem::path path;
    if (!path_argument(vm, "stat", 0, path)) {
        return 0;
    }
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(path, error);
    if (error) {
        filesystem_error(vm, "stat", "cannot inspect path", error);
        return 0;
    }
    if (!std::filesystem::exists(status)) {
        os_runtime_error(vm, "stat", "path does not exist");
        return 0;
    }

    Value result = Value::from_plain_object(vm.allocate<PlainObject>());
    auto result_root = vm.gc.root(result);
    PlainObject& object = *result.as_plain_object();

    Value is_file(std::filesystem::is_regular_file(status));
    Value isfile = vm.make_c_function(builtin_os_stat_predicate, 0, &is_file, 1);
    auto isfile_root = vm.gc.root(isfile);
    object.set_field(vm.make_string_value("isfile"), isfile);

    Value is_directory(std::filesystem::is_directory(status));
    Value isdir = vm.make_c_function(builtin_os_stat_predicate, 0, &is_directory, 1);
    auto isdir_root = vm.gc.root(isdir);
    object.set_field(vm.make_string_value("isdir"), isdir);

    Value size = Value::null();
    if (std::filesystem::is_regular_file(status)) {
        const std::uintmax_t byte_count = std::filesystem::file_size(path, error);
        if (error) {
            filesystem_error(vm, "stat", "cannot get file size", error);
            return 0;
        }
        size = Value(static_cast<std::int64_t>(byte_count));
    }
    object.set_field(vm.make_string_value("size"), size);
    object.frozen = true;
    vm.current_thread()->stack.set_local(0, result);
    return 1;
}

int builtin_os_listdir_next(VM& vm) {
    Thread& thread = *vm.current_thread();
    ClosureObject* closure = thread.current_closure();
    if (closure == nullptr || !closure->is_c_function() || closure->upvalue_count != 2) {
        os_runtime_error(vm, "listdir", "iterator state is invalid");
        return 0;
    }

    const Value& entries_value = vm.read_upvalue(*closure->upvalues[0]);
    const Value& index_value = vm.read_upvalue(*closure->upvalues[1]);
    if (!entries_value.is_instance() || !index_value.is_int() || index_value.as_int() < 0) {
        os_runtime_error(vm, "listdir", "iterator state is invalid");
        return 0;
    }
    DirectoryEntriesObject* entries = dynamic_cast<DirectoryEntriesObject*>(entries_value.as_instance());
    if (entries == nullptr) {
        os_runtime_error(vm, "listdir", "iterator state is invalid");
        return 0;
    }

    const std::uint64_t index = static_cast<std::uint64_t>(index_value.as_int());
    if (entries->entries == nullptr || index >= entries->entries->size) {
        vm.gc.release_linked(std::exchange(entries->entries, nullptr));
        return 0;
    }
    vm.write_upvalue(*closure->upvalues[1], Value(static_cast<std::int64_t>(index + 1)));
    thread.stack.set_local(0, entries->entries->data()[static_cast<std::size_t>(index)]);
    return 1;
}

int builtin_os_listdir(VM& vm) {
    if (!expect_arguments(vm, "listdir", 1)) {
        return 0;
    }
    std::filesystem::path path;
    if (!path_argument(vm, "listdir", 0, path)) {
        return 0;
    }

    Value entries_value = Value::from_instance(vm.allocate<DirectoryEntriesObject>(vm.object_class));
    auto entries_root = vm.gc.root(entries_value);
    DirectoryEntriesObject& entries = *static_cast<DirectoryEntriesObject*>(entries_value.as_instance());
    std::error_code error;
    std::filesystem::directory_iterator iterator(path, error);
    const std::filesystem::directory_iterator end;
    if (error) {
        filesystem_error(vm, "listdir", "cannot list directory", error);
        return 0;
    }
    while (iterator != end) {
        entries.append(vm, vm.make_string_value(iterator->path().filename().u8string()));
        iterator.increment(error);
        if (error) {
            filesystem_error(vm, "listdir", "cannot list directory", error);
            return 0;
        }
    }
    if (entries.entries != nullptr) {
        Value* first = entries.entries->data();
        std::sort(first, first + entries.entries->size,
            [](const Value& left, const Value& right) { return left.as_string_view() < right.as_string_view(); });
    }

    const Value captures[] = {entries_value, Value(static_cast<std::int64_t>(0))};
    vm.current_thread()->stack.set_local(0, vm.make_c_function(builtin_os_listdir_next, 0, captures, 2));
    return 1;
}

int builtin_os_mkdir(VM& vm) {
    if (!expect_arguments(vm, "mkdir", 1)) {
        return 0;
    }
    std::filesystem::path path;
    if (!path_argument(vm, "mkdir", 0, path)) {
        return 0;
    }
    std::error_code error;
    const bool created = std::filesystem::create_directory(path, error);
    if (error) {
        filesystem_error(vm, "mkdir", "cannot create directory", error);
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(created));
    return 1;
}

int builtin_os_remove(VM& vm) {
    if (!expect_arguments(vm, "remove", 1)) {
        return 0;
    }
    std::filesystem::path path;
    if (!path_argument(vm, "remove", 0, path)) {
        return 0;
    }
    std::error_code error;
    const bool removed = std::filesystem::remove(path, error);
    if (error) {
        filesystem_error(vm, "remove", "cannot remove path", error);
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(removed));
    return 1;
}

int builtin_os_rename(VM& vm) {
    if (!expect_arguments(vm, "rename", 2)) {
        return 0;
    }
    std::filesystem::path source;
    std::filesystem::path destination;
    if (!path_argument(vm, "rename", 0, source) || !path_argument(vm, "rename", 1, destination)) {
        return 0;
    }
    std::error_code error;
    std::filesystem::rename(source, destination, error);
    if (error) {
        filesystem_error(vm, "rename", "cannot rename path", error);
    }
    return 0;
}

template <std::filesystem::path (std::filesystem::path::*Operation)() const> int builtin_os_path_part(VM& vm) {
    const char* function = Operation == &std::filesystem::path::filename      ? "base"
                           : Operation == &std::filesystem::path::parent_path ? "dir"
                                                                              : "ext";
    if (!expect_arguments(vm, function, 1)) {
        return 0;
    }
    std::filesystem::path path;
    if (!path_argument(vm, function, 0, path)) {
        return 0;
    }
    vm.current_thread()->stack.set_local(0, vm.make_string((path.*Operation)().u8string()));
    return 1;
}

int builtin_os_join(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() == 0) {
        os_runtime_error(vm, "join", "expects at least 1 argument");
        return 0;
    }
    std::filesystem::path result;
    for (std::size_t index = 0; index < thread.argument_count(); ++index) {
        std::filesystem::path component;
        if (!path_argument(vm, "join", static_cast<int>(index), component)) {
            return 0;
        }
        result /= component;
    }
    thread.stack.set_local(0, vm.make_string(result.u8string()));
    return 1;
}

} // namespace

void register_os(VM& vm) {
    const StringValue name = vm.make_string_value(OS_GLOBAL_NAME);
    auto name_root = vm.gc.root(name.as_value());
    Value os_value = Value::from_class(vm.make_class(name, false));
    auto os_root = vm.gc.root(os_value);
    ClassObject& os = *os_value.as_class();

    set_native_function(vm, os, "exit", builtin_os_exit, 1);
    set_native_function(vm, os, "exec", builtin_os_exec, 1);
    set_native_function(vm, os, "getenv", builtin_os_getenv, 1);
    set_native_function(vm, os, "cwd", builtin_os_cwd, 0);
    set_native_function(vm, os, "exists", builtin_os_exists, 1);
    set_native_function(vm, os, "stat", builtin_os_stat, 1);
    set_native_function(vm, os, "listdir", builtin_os_listdir, 1);
    set_native_function(vm, os, "mkdir", builtin_os_mkdir, 1);
    set_native_function(vm, os, "remove", builtin_os_remove, 1);
    set_native_function(vm, os, "rename", builtin_os_rename, 2);
    set_native_function(vm, os, "base", builtin_os_path_part<&std::filesystem::path::filename>, 1);
    set_native_function(vm, os, "dir", builtin_os_path_part<&std::filesystem::path::parent_path>, 1);
    set_native_function(vm, os, "ext", builtin_os_path_part<&std::filesystem::path::extension>, 1);
    set_native_function(vm, os, "join", builtin_os_join, 1);
    const char separator = static_cast<char>(std::filesystem::path::preferred_separator);
    os.set_field(vm.make_string_value("separator"), vm.make_string(std::string_view(&separator, 1)));
    os.frozen = true;
    vm.define_global(OS_GLOBAL_NAME, os_value);
}

} // namespace alang
