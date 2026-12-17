#include "stdlib/io.h"

#include "stdlib/bytes.h"

#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

namespace alang {

IOFileObject::~IOFileObject() {
    if (is_owned() && file != nullptr) {
        std::fclose(file);
    }
}

std::FILE* IOFileObject::handle() const noexcept {
    switch (kind) {
        case IOFileKind::Owned:
            return file;
        case IOFileKind::StandardInput:
            return owner->input();
        case IOFileKind::StandardOutput:
            return owner->output();
        case IOFileKind::StandardError:
            return owner->error_output();
    }
    return nullptr;
}

namespace {

void io_runtime_error(VM& vm, const char* function, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": io." + function + ": " + std::string(message));
}

void io_system_error(VM& vm, const char* function, const char* action) {
    const int error = errno;
    const char* detail = error == 0 ? nullptr : std::strerror(error);
    std::string message(action);
    if (detail != nullptr) {
        message += ": ";
        message += detail;
    }
    io_runtime_error(vm, function, message);
}

void add_native_class_member(VM& vm, ClassObject& class_value, const char* name, CFunction function, std::size_t arity,
    bool is_method) {
    Value callable = vm.make_c_function(function, arity);
    auto root = vm.gc.root(callable);
    const StringValue member_name = vm.make_string_value(name);
    if (is_method) {
        class_value.add_method(member_name, callable.as_closure());
    } else {
        class_value.set_field(member_name, callable);
    }
}

IOFileObject* file_receiver(VM& vm, const char* method_name, bool allow_closed = false) {
    const Value& receiver = vm.current_thread()->stack.local(0);
    if (!receiver.is_instance()) {
        io_runtime_error(vm, method_name, "receiver must be file");
        return nullptr;
    }
    IOFileObject* file = dynamic_cast<IOFileObject*>(receiver.as_instance());
    if (file == nullptr) {
        io_runtime_error(vm, method_name, "receiver must be file");
        return nullptr;
    }
    if (!allow_closed && file->is_closed()) {
        io_runtime_error(vm, method_name, "file is closed");
        return nullptr;
    }
    return file;
}

bool string_argument(VM& vm, const char* function, const Value& value, const char* argument_name, std::string& result) {
    if (!value.is_string()) {
        io_runtime_error(vm, function, std::string(argument_name) + " must be string");
        return false;
    }
    const std::string_view source = value.as_string_view();
    if (source.find('\0') != std::string_view::npos) {
        io_runtime_error(vm, function, std::string(argument_name) + " contains a null byte");
        return false;
    }
    result.assign(source.data(), source.size());
    return true;
}

bool valid_open_mode(std::string_view mode) noexcept {
    constexpr std::string_view modes[] = {
        "r", "w", "a", "r+", "w+", "a+", "rb", "wb", "ab", "r+b", "w+b", "a+b", "rb+", "wb+", "ab+"};
    for (const std::string_view candidate : modes) {
        if (mode == candidate) {
            return true;
        }
    }
    return false;
}

bool size_argument(VM& vm, const char* function, const Value& value, std::size_t& result) {
    if (!value.is_int()) {
        io_runtime_error(vm, function, "size must be int");
        return false;
    }
    const std::int64_t size = value.as_int();
    if (size < 0 ||
        static_cast<std::uint64_t>(size) > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        io_runtime_error(vm, function, "size must be non-negative");
        return false;
    }
    result = static_cast<std::size_t>(size);
    return true;
}

ClassObject* file_class(VM& vm) {
    const Value* io = vm.find_global(IO_GLOBAL_NAME);
    if (io == nullptr || !io->is_class()) {
        return nullptr;
    }
    const Value* value = io->as_class()->find_field(IO_FILE_CLASS_FIELD_NAME);
    return value != nullptr && value->is_class() ? value->as_class() : nullptr;
}

ClassObject* bytes_class(VM& vm) {
    const Value* value = vm.find_global(BYTES_GLOBAL_NAME);
    return value != nullptr && value->is_class() ? value->as_class() : nullptr;
}

int builtin_io_open(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2) {
        io_runtime_error(vm, "open", "expects path and mode");
        return 0;
    }
    std::string path;
    std::string mode;
    if (!string_argument(vm, "open", thread.stack.local(0), "path", path) ||
        !string_argument(vm, "open", thread.stack.local(1), "mode", mode)) {
        return 0;
    }
    if (!valid_open_mode(mode)) {
        io_runtime_error(vm, "open", "mode must be a standard C fopen mode");
        return 0;
    }

    errno = 0;
    std::FILE* handle = std::fopen(path.c_str(), mode.c_str());
    if (handle == nullptr) {
        io_system_error(vm, "open", "cannot open file");
        return 0;
    }
    ClassObject* type = file_class(vm);
    if (type == nullptr) {
        std::fclose(handle);
        io_runtime_error(vm, "open", "file class is not registered");
        return 0;
    }

    IOFileObject* object = nullptr;
    try {
        object = vm.allocate<IOFileObject>(&vm, type, handle, IOFileKind::Owned);
    } catch (...) {
        std::fclose(handle);
        throw;
    }
    thread.stack.set_local(0, Value::from_instance(object));
    return 1;
}

int builtin_file_close(VM& vm) {
    IOFileObject* file = file_receiver(vm, "close", true);
    if (file == nullptr) {
        return 0;
    }
    if (vm.current_thread()->argument_count() != 1) {
        io_runtime_error(vm, "close", "expects no arguments");
        return 0;
    }
    if (!file->is_owned()) {
        io_runtime_error(vm, "close", "cannot close a standard stream");
        return 0;
    }
    if (file->file == nullptr) {
        io_runtime_error(vm, "close", "file is already closed");
        return 0;
    }

    std::FILE* handle = file->file;
    file->file = nullptr;
    errno = 0;
    if (std::fclose(handle) != 0) {
        io_system_error(vm, "close", "cannot close file");
    }
    return 0;
}

int builtin_file_flush(VM& vm) {
    IOFileObject* file = file_receiver(vm, "flush");
    if (file == nullptr) {
        return 0;
    }
    if (vm.current_thread()->argument_count() != 1) {
        io_runtime_error(vm, "flush", "expects no arguments");
        return 0;
    }
    errno = 0;
    if (std::fflush(file->handle()) != 0) {
        io_system_error(vm, "flush", "cannot flush file");
    }
    return 0;
}

int builtin_file_read(VM& vm) {
    IOFileObject* file = file_receiver(vm, "read");
    if (file == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2) {
        io_runtime_error(vm, "read", "expects 1 size");
        return 0;
    }
    std::size_t size = 0;
    if (!size_argument(vm, "read", thread.stack.local(1), size)) {
        return 0;
    }
    ClassObject* type = bytes_class(vm);
    if (type == nullptr) {
        io_runtime_error(vm, "read", "bytes class is not registered");
        return 0;
    }

    Value result = Value::from_instance(vm.allocate<BytesObject>(type, size));
    auto root = vm.gc.root(result);
    BytesObject* bytes = static_cast<BytesObject*>(result.as_instance());
    const std::size_t count = size == 0 ? 0 : std::fread(bytes->data.data(), 1, bytes->data.size(), file->handle());
    if (count != size && std::ferror(file->handle()) != 0) {
        io_system_error(vm, "read", "cannot read file");
        return 0;
    }
    bytes->data.resize(count);
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_file_write(VM& vm) {
    IOFileObject* file = file_receiver(vm, "write");
    if (file == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2) {
        io_runtime_error(vm, "write", "expects 1 string or bytes value");
        return 0;
    }

    const Value& value = thread.stack.local(1);
    const void* data = nullptr;
    std::size_t size = 0;
    if (value.is_string()) {
        const std::string_view string = value.as_string_view();
        data = string.data();
        size = string.size();
    } else {
        const BytesObject* bytes =
            value.is_instance() ? dynamic_cast<const BytesObject*>(value.as_instance()) : nullptr;
        if (bytes == nullptr) {
            io_runtime_error(vm, "write", "value must be string or bytes");
            return 0;
        }
        data = bytes->data.data();
        size = bytes->data.size();
    }

    const std::size_t count = size == 0 ? 0 : std::fwrite(data, 1, size, file->handle());
    if (count != size) {
        io_system_error(vm, "write", "cannot write file");
        return 0;
    }
    if (count > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        io_runtime_error(vm, "write", "result does not fit in int");
        return 0;
    }
    thread.stack.set_local(0, Value(static_cast<std::int64_t>(count)));
    return 1;
}

int builtin_file_seek(VM& vm) {
    IOFileObject* file = file_receiver(vm, "seek");
    if (file == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2 && thread.argument_count() != 3) {
        io_runtime_error(vm, "seek", "expects offset and optional origin");
        return 0;
    }
    if (!thread.stack.local(1).is_int()) {
        io_runtime_error(vm, "seek", "offset must be int");
        return 0;
    }
    const std::int64_t offset = thread.stack.local(1).as_int();
    if (offset < LONG_MIN || offset > LONG_MAX) {
        io_runtime_error(vm, "seek", "offset is outside the C long range");
        return 0;
    }
    int origin = SEEK_SET;
    if (thread.argument_count() == 3) {
        if (!thread.stack.local(2).is_int()) {
            io_runtime_error(vm, "seek", "origin must be an io.seek_* constant");
            return 0;
        }
        const std::int64_t value = thread.stack.local(2).as_int();
        if (value != SEEK_SET && value != SEEK_CUR && value != SEEK_END) {
            io_runtime_error(vm, "seek", "origin must be an io.seek_* constant");
            return 0;
        }
        origin = static_cast<int>(value);
    }
    errno = 0;
    if (std::fseek(file->handle(), static_cast<long>(offset), origin) != 0) {
        io_system_error(vm, "seek", "cannot seek file");
    }
    return 0;
}

int builtin_file_tell(VM& vm) {
    IOFileObject* file = file_receiver(vm, "tell");
    if (file == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        io_runtime_error(vm, "tell", "expects no arguments");
        return 0;
    }
    errno = 0;
    const long position = std::ftell(file->handle());
    if (position < 0) {
        io_system_error(vm, "tell", "cannot tell file position");
        return 0;
    }
    thread.stack.set_local(0, Value(static_cast<std::int64_t>(position)));
    return 1;
}

int builtin_file_eof(VM& vm) {
    IOFileObject* file = file_receiver(vm, "eof");
    if (file == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        io_runtime_error(vm, "eof", "expects no arguments");
        return 0;
    }
    thread.stack.set_local(0, Value(std::feof(file->handle()) != 0));
    return 1;
}

int builtin_file_error(VM& vm) {
    IOFileObject* file = file_receiver(vm, "error");
    if (file == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        io_runtime_error(vm, "error", "expects no arguments");
        return 0;
    }
    thread.stack.set_local(0, Value(std::ferror(file->handle()) != 0));
    return 1;
}

int builtin_file_clearerr(VM& vm) {
    IOFileObject* file = file_receiver(vm, "clearerr");
    if (file == nullptr) {
        return 0;
    }
    if (vm.current_thread()->argument_count() != 1) {
        io_runtime_error(vm, "clearerr", "expects no arguments");
        return 0;
    }
    std::clearerr(file->handle());
    return 0;
}

Value make_standard_file(VM& vm, ClassObject* type, IOFileKind kind) {
    return Value::from_instance(vm.allocate<IOFileObject>(&vm, type, nullptr, kind));
}

} // namespace

void register_io(VM& vm) {
    if (vm.find_global(BYTES_GLOBAL_NAME) == nullptr) {
        register_bytes(vm);
    }

    const StringValue file_name = vm.make_string_value("file");
    auto file_name_root = vm.gc.root(file_name.as_value());
    Value file_type = Value::from_class(vm.make_class(file_name, false));
    auto file_type_root = vm.gc.root(file_type);
    ClassObject& file_class_value = *file_type.as_class();

    add_native_class_member(vm, file_class_value, "close", builtin_file_close, 1, true);
    add_native_class_member(vm, file_class_value, "flush", builtin_file_flush, 1, true);
    add_native_class_member(vm, file_class_value, "read", builtin_file_read, 2, true);
    add_native_class_member(vm, file_class_value, "write", builtin_file_write, 2, true);
    add_native_class_member(vm, file_class_value, "seek", builtin_file_seek, 3, true);
    add_native_class_member(vm, file_class_value, "tell", builtin_file_tell, 1, true);
    add_native_class_member(vm, file_class_value, "eof", builtin_file_eof, 1, true);
    add_native_class_member(vm, file_class_value, "error", builtin_file_error, 1, true);
    add_native_class_member(vm, file_class_value, "clearerr", builtin_file_clearerr, 1, true);
    file_class_value.frozen = true;

    const StringValue io_name = vm.make_string_value(IO_GLOBAL_NAME);
    auto io_name_root = vm.gc.root(io_name.as_value());
    Value io_type = Value::from_class(vm.make_class(io_name, false));
    auto io_type_root = vm.gc.root(io_type);
    ClassObject& io_class_value = *io_type.as_class();

    add_native_class_member(vm, io_class_value, "open", builtin_io_open, 2, false);
    io_class_value.set_field(vm.make_string_value(IO_FILE_CLASS_FIELD_NAME), file_type);
    io_class_value.set_field(vm.make_string_value("seek_set"), Value(static_cast<std::int64_t>(SEEK_SET)));
    io_class_value.set_field(vm.make_string_value("seek_cur"), Value(static_cast<std::int64_t>(SEEK_CUR)));
    io_class_value.set_field(vm.make_string_value("seek_end"), Value(static_cast<std::int64_t>(SEEK_END)));

    Value input = make_standard_file(vm, file_type.as_class(), IOFileKind::StandardInput);
    auto input_root = vm.gc.root(input);
    Value output = make_standard_file(vm, file_type.as_class(), IOFileKind::StandardOutput);
    auto output_root = vm.gc.root(output);
    Value error = make_standard_file(vm, file_type.as_class(), IOFileKind::StandardError);
    auto error_root = vm.gc.root(error);
    input.as_instance()->frozen = true;
    output.as_instance()->frozen = true;
    error.as_instance()->frozen = true;
    io_class_value.set_field(vm.make_string_value("stdin"), input);
    io_class_value.set_field(vm.make_string_value("stdout"), output);
    io_class_value.set_field(vm.make_string_value("stderr"), error);
    io_class_value.frozen = true;
    vm.define_global(IO_GLOBAL_NAME, io_type);
}

} // namespace alang
