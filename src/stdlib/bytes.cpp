#include "stdlib/bytes.h"

#include "alang/native.h"
#include "alang/vm.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace alang {
void ByteElements::resize(std::size_t requested) {
    const std::size_t previous_size = size();
    if (requested == 0) {
        clear();
        return;
    }
    const bool growing = requested > capacity();
    const bool shrinking = requested < previous_size && requested <= capacity() / 4;
    if (growing || shrinking) {
        auto owner_root = vm.gc.root(owner);
        const std::size_t old_capacity = capacity();
        const std::size_t doubled = old_capacity > std::numeric_limits<std::size_t>::max() / 2
                                        ? std::numeric_limits<std::size_t>::max()
                                        : old_capacity * 2;
        const std::size_t next_capacity = growing ? std::max(requested, doubled) : requested * 2;
        SlotBufferObject<std::uint8_t>* replacement = vm.allocate_extra<SlotBufferObject<std::uint8_t>>(
            SlotBufferObject<std::uint8_t>::extra_size(next_capacity), next_capacity);
        const std::size_t copy_count = std::min(previous_size, requested);
        if (copy_count != 0) {
            std::memcpy(replacement->data(), data(), copy_count);
        }
        replacement->size = copy_count;
        SlotBufferObject<std::uint8_t>* previous = buffer;
        buffer = replacement;
        vm.gc.release_linked(previous);
    }
    if (requested > previous_size) {
        std::memset(data() + previous_size, 0, requested - previous_size);
    }
    if (buffer != nullptr) {
        buffer->size = requested;
    }
}

void ByteElements::clear() noexcept { vm.gc.release_linked(std::exchange(buffer, nullptr)); }

void BytesObject::trace(GarbageCollector& collector) {
    ObjectInstance::trace(collector);
    collector.mark(data.storage());
}

ByteOrder native_byte_order() noexcept {
    const std::uint16_t value = 1;
    std::uint8_t first_byte = 0;
    std::memcpy(&first_byte, &value, sizeof(first_byte));
    return first_byte == 1 ? ByteOrder::Little : ByteOrder::Big;
}

BytesObject* as_bytes(const Value& value) noexcept {
    return value.is_instance() ? dynamic_cast<BytesObject*>(value.as_instance()) : nullptr;
}

Value make_bytes(VM& vm, std::size_t size, ByteOrder byte_order) {
    const Value* type = vm.find_global(BYTES_GLOBAL_NAME);
    if (type == nullptr || !type->is_class()) {
        throw std::logic_error("bytes class is not registered");
    }
    if (byte_order != ByteOrder::Little && byte_order != ByteOrder::Big) {
        throw std::invalid_argument("invalid byte order");
    }
    BytesObject* object = vm.allocate<BytesObject>(vm, type->as_class(), byte_order);
    object->data.resize(size);
    return Value::from_instance(object);
}

namespace {

enum class IntegerFormat : std::size_t {
    I8,
    I16,
    I32,
    I64,
    U8,
    U16,
    U32,
};

struct IntegerFormatInfo {
    const char* read_name;
    const char* write_name;
    std::size_t width;
    bool is_signed;
};

constexpr IntegerFormatInfo INTEGER_FORMATS[] = {
    {"read_i8", "write_i8", 1, true},
    {"read_i16", "write_i16", 2, true},
    {"read_i32", "write_i32", 4, true},
    {"read_i64", "write_i64", 8, true},
    {"read_u8", "write_u8", 1, false},
    {"read_u16", "write_u16", 2, false},
    {"read_u32", "write_u32", 4, false},
};

enum class FloatFormat : std::size_t {
    F32,
    F64,
};

struct FloatFormatInfo {
    const char* read_name;
    const char* write_name;
    std::size_t width;
};

constexpr FloatFormatInfo FLOAT_FORMATS[] = {
    {"read_f32", "write_f32", 4},
    {"read_f64", "write_f64", 8},
};

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559, "bytes f32 requires IEEE-754 binary32");
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559, "bytes f64 requires IEEE-754 binary64");

const ByteOrder NATIVE_BYTE_ORDER = native_byte_order();

void bytes_runtime_error(VM& vm, const std::string& message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + message);
}

BytesObject* bytes_receiver(VM& vm, const char* method_name) {
    const Value& receiver = vm.current_thread()->stack.local(0);
    if (!receiver.is_instance()) {
        bytes_runtime_error(vm, std::string("bytes.") + method_name + " receiver must be bytes");
        return nullptr;
    }
    BytesObject* bytes = dynamic_cast<BytesObject*>(receiver.as_instance());
    if (bytes == nullptr) {
        bytes_runtime_error(vm, std::string("bytes.") + method_name + " receiver must be bytes");
    }
    return bytes;
}

bool size_argument(VM& vm, const char* method_name, const Value& value, std::size_t& result) {
    if (!value.is_int()) {
        bytes_runtime_error(vm, std::string("bytes.") + method_name + " size must be int");
        return false;
    }
    const std::int64_t size = value.as_int();
    if (size < 0 ||
        static_cast<std::uint64_t>(size) > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        bytes_runtime_error(vm, std::string("bytes.") + method_name + " size must be non-negative");
        return false;
    }
    result = static_cast<std::size_t>(size);
    return true;
}

bool checked_offset(VM& vm, const char* method_name, const Value& value, std::size_t width, std::size_t size,
    std::size_t& result) {
    if (!value.is_int()) {
        bytes_runtime_error(vm, std::string("bytes.") + method_name + " offset must be int");
        return false;
    }
    const std::int64_t offset = value.as_int();
    if (offset < 0 ||
        static_cast<std::uint64_t>(offset) > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        bytes_runtime_error(vm, std::string("bytes.") + method_name + " offset out of range");
        return false;
    }
    result = static_cast<std::size_t>(offset);
    if (result > size || width > size - result) {
        bytes_runtime_error(vm, std::string("bytes.") + method_name + " offset out of range");
        return false;
    }
    return true;
}

bool byte_order_argument(VM& vm, const char* function_name, const Value& value, ByteOrder& result) {
    if (!value.is_int() || (value.as_int() != static_cast<std::int64_t>(ByteOrder::Little) &&
                               value.as_int() != static_cast<std::int64_t>(ByteOrder::Big))) {
        bytes_runtime_error(vm,
            std::string("bytes.") + function_name + " endian must be bytes.little_endian or bytes.big_endian");
        return false;
    }
    result = static_cast<ByteOrder>(value.as_int());
    return true;
}

std::uint64_t read_unsigned(const BytesObject& bytes, std::size_t offset, std::size_t width) {
    std::uint8_t native_bytes[8]{};
    std::memcpy(native_bytes, bytes.data.data() + offset, width);
    if (bytes.byte_order != NATIVE_BYTE_ORDER) {
        std::reverse(native_bytes, native_bytes + width);
    }

    switch (width) {
        case 1:
            return native_bytes[0];
        case 2: {
            std::uint16_t value = 0;
            std::memcpy(&value, native_bytes, sizeof(value));
            return value;
        }
        case 4: {
            std::uint32_t value = 0;
            std::memcpy(&value, native_bytes, sizeof(value));
            return value;
        }
        default: {
            std::uint64_t value = 0;
            std::memcpy(&value, native_bytes, sizeof(value));
            return value;
        }
    }
}

void write_unsigned(BytesObject& bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    std::uint8_t native_bytes[8]{};
    switch (width) {
        case 1:
            native_bytes[0] = static_cast<std::uint8_t>(value);
            break;
        case 2: {
            const std::uint16_t narrowed = static_cast<std::uint16_t>(value);
            std::memcpy(native_bytes, &narrowed, sizeof(narrowed));
            break;
        }
        case 4: {
            const std::uint32_t narrowed = static_cast<std::uint32_t>(value);
            std::memcpy(native_bytes, &narrowed, sizeof(narrowed));
            break;
        }
        default:
            std::memcpy(native_bytes, &value, sizeof(value));
            break;
    }
    if (bytes.byte_order != NATIVE_BYTE_ORDER) {
        std::reverse(native_bytes, native_bytes + width);
    }
    std::memcpy(bytes.data.data() + offset, native_bytes, width);
}

std::uint64_t width_mask(std::size_t width) {
    return width == 8 ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t{1} << (width * 8)) - 1;
}

std::int64_t signed_value(std::uint64_t raw, std::size_t width) {
    const std::uint64_t mask = width_mask(width);
    const std::uint64_t sign = std::uint64_t{1} << (width * 8 - 1);
    if ((raw & sign) == 0) {
        return static_cast<std::int64_t>(raw);
    }
    return -1 - static_cast<std::int64_t>((~raw) & mask);
}

bool read_argument_count(VM& vm, const char* method_name) {
    if (vm.current_thread()->argument_count() == 2) {
        return true;
    }
    bytes_runtime_error(vm, std::string("bytes.") + method_name + " expects 1 offset");
    return false;
}

bool write_argument_count(VM& vm, const char* method_name) {
    if (vm.current_thread()->argument_count() == 3) {
        return true;
    }
    bytes_runtime_error(vm, std::string("bytes.") + method_name + " expects an offset and value");
    return false;
}

template <IntegerFormat Format> int builtin_bytes_read_integer(VM& vm) {
    const IntegerFormatInfo& info = INTEGER_FORMATS[static_cast<std::size_t>(Format)];
    BytesObject* bytes = bytes_receiver(vm, info.read_name);
    if (bytes == nullptr || !read_argument_count(vm, info.read_name)) {
        return 0;
    }

    Thread& thread = *vm.current_thread();
    std::size_t offset = 0;
    if (!checked_offset(vm, info.read_name, thread.stack.local(1), info.width, bytes->data.size(), offset)) {
        return 0;
    }
    const std::uint64_t raw = read_unsigned(*bytes, offset, info.width);
    const std::int64_t result = info.is_signed ? signed_value(raw, info.width) : static_cast<std::int64_t>(raw);
    thread.stack.set_local(0, Value(result));
    return 1;
}

template <IntegerFormat Format> int builtin_bytes_write_integer(VM& vm) {
    const IntegerFormatInfo& info = INTEGER_FORMATS[static_cast<std::size_t>(Format)];
    BytesObject* bytes = bytes_receiver(vm, info.write_name);
    if (bytes == nullptr || !write_argument_count(vm, info.write_name)) {
        return 0;
    }

    Thread& thread = *vm.current_thread();
    std::size_t offset = 0;
    if (!checked_offset(vm, info.write_name, thread.stack.local(1), info.width, bytes->data.size(), offset)) {
        return 0;
    }
    const Value& argument = thread.stack.local(2);
    if (!argument.is_int()) {
        bytes_runtime_error(vm, std::string("bytes.") + info.write_name + " value must be int");
        return 0;
    }

    const std::int64_t value = argument.as_int();
    const std::uint64_t mask = width_mask(info.width);
    if (info.is_signed) {
        if (info.width != 8) {
            const std::size_t bits = info.width * 8;
            const std::int64_t minimum = -(std::int64_t{1} << (bits - 1));
            const std::int64_t maximum = (std::int64_t{1} << (bits - 1)) - 1;
            if (value < minimum || value > maximum) {
                bytes_runtime_error(vm, std::string("bytes.") + info.write_name + " value out of range");
                return 0;
            }
        }
    } else if (value < 0 || static_cast<std::uint64_t>(value) > mask) {
        bytes_runtime_error(vm, std::string("bytes.") + info.write_name + " value out of range");
        return 0;
    }

    write_unsigned(*bytes, offset, info.width, static_cast<std::uint64_t>(value) & mask);
    return 0;
}

template <FloatFormat Format> int builtin_bytes_read_float(VM& vm) {
    const FloatFormatInfo& info = FLOAT_FORMATS[static_cast<std::size_t>(Format)];
    BytesObject* bytes = bytes_receiver(vm, info.read_name);
    if (bytes == nullptr || !read_argument_count(vm, info.read_name)) {
        return 0;
    }

    Thread& thread = *vm.current_thread();
    std::size_t offset = 0;
    if (!checked_offset(vm, info.read_name, thread.stack.local(1), info.width, bytes->data.size(), offset)) {
        return 0;
    }
    const std::uint64_t raw = read_unsigned(*bytes, offset, info.width);
    double result = 0;
    if (info.width == 4) {
        const std::uint32_t bits = static_cast<std::uint32_t>(raw);
        float value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        result = value;
    } else {
        std::memcpy(&result, &raw, sizeof(result));
    }
    thread.stack.set_local(0, Value(result));
    return 1;
}

template <FloatFormat Format> int builtin_bytes_write_float(VM& vm) {
    const FloatFormatInfo& info = FLOAT_FORMATS[static_cast<std::size_t>(Format)];
    BytesObject* bytes = bytes_receiver(vm, info.write_name);
    if (bytes == nullptr || !write_argument_count(vm, info.write_name)) {
        return 0;
    }

    Thread& thread = *vm.current_thread();
    std::size_t offset = 0;
    if (!checked_offset(vm, info.write_name, thread.stack.local(1), info.width, bytes->data.size(), offset)) {
        return 0;
    }
    const Value& argument = thread.stack.local(2);
    if (!argument.is_int() && !argument.is_float()) {
        bytes_runtime_error(vm, std::string("bytes.") + info.write_name + " value must be int or float");
        return 0;
    }
    const double value = argument.is_int() ? static_cast<double>(argument.as_int()) : argument.as_float();

    std::uint64_t raw = 0;
    if (info.width == 4) {
        const float narrowed = static_cast<float>(value);
        std::uint32_t bits = 0;
        std::memcpy(&bits, &narrowed, sizeof(bits));
        raw = bits;
    } else {
        std::memcpy(&raw, &value, sizeof(raw));
    }
    write_unsigned(*bytes, offset, info.width, raw);
    return 0;
}

BytesObject* create_bytes(VM& vm, std::size_t size, ByteOrder byte_order, Value& result) {
    const Value* bytes_class = vm.find_global(BYTES_GLOBAL_NAME);
    if (bytes_class == nullptr || !bytes_class->is_class()) {
        bytes_runtime_error(vm, "bytes class is not registered");
        return nullptr;
    }
    result = make_bytes(vm, size, byte_order);
    return static_cast<BytesObject*>(result.as_instance());
}

int builtin_bytes_create(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() > 2) {
        bytes_runtime_error(vm, "bytes.create expects an optional size and endian");
        return 0;
    }
    std::size_t size = 0;
    if (thread.argument_count() == 1 && !size_argument(vm, "create", thread.stack.local(0), size)) {
        return 0;
    }
    ByteOrder byte_order = NATIVE_BYTE_ORDER;
    if (thread.argument_count() == 2 && (!size_argument(vm, "create", thread.stack.local(0), size) ||
                                            !byte_order_argument(vm, "create", thread.stack.local(1), byte_order))) {
        return 0;
    }
    Value result = Value::null();
    if (create_bytes(vm, size, byte_order, result) == nullptr) {
        return 0;
    }
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_bytes_from_string(VM& vm) {
    Thread& thread = *vm.current_thread();
    if ((thread.argument_count() != 1 && thread.argument_count() != 2) || !thread.stack.local(0).is_string()) {
        bytes_runtime_error(vm, "bytes.from_string expects a string and optional endian");
        return 0;
    }
    ByteOrder byte_order = NATIVE_BYTE_ORDER;
    if (thread.argument_count() == 2 && !byte_order_argument(vm, "from_string", thread.stack.local(1), byte_order)) {
        return 0;
    }
    const std::string_view source = thread.stack.local(0).as_string_view();
    Value result = Value::null();
    BytesObject* bytes = create_bytes(vm, source.size(), byte_order, result);
    if (bytes == nullptr) {
        return 0;
    }
    if (!source.empty()) {
        std::copy(source.begin(), source.end(), bytes->data.begin());
    }
    thread.stack.set_local(0, result);
    return 1;
}

int hex_digit_value(char digit) noexcept {
    if (digit >= '0' && digit <= '9') {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f') {
        return digit - 'a' + 10;
    }
    if (digit >= 'A' && digit <= 'F') {
        return digit - 'A' + 10;
    }
    return -1;
}

int builtin_bytes_from_hex(VM& vm) {
    Thread& thread = *vm.current_thread();
    if ((thread.argument_count() != 1 && thread.argument_count() != 2) || !thread.stack.local(0).is_string()) {
        bytes_runtime_error(vm, "bytes.from_hex expects a string and optional endian");
        return 0;
    }

    ByteOrder byte_order = NATIVE_BYTE_ORDER;
    if (thread.argument_count() == 2 && !byte_order_argument(vm, "from_hex", thread.stack.local(1), byte_order)) {
        return 0;
    }

    std::string_view source = thread.stack.local(0).as_string_view();
    if (source.size() >= 2 && source[0] == '0' && (source[1] == 'x' || source[1] == 'X')) {
        source.remove_prefix(2);
    }
    if (source.size() % 2 != 0) {
        bytes_runtime_error(vm, "bytes.from_hex expects an even number of hexadecimal digits");
        return 0;
    }
    for (char digit : source) {
        if (hex_digit_value(digit) < 0) {
            bytes_runtime_error(vm, "bytes.from_hex contains a non-hexadecimal character");
            return 0;
        }
    }

    Value result = Value::null();
    BytesObject* bytes = create_bytes(vm, source.size() / 2, byte_order, result);
    if (bytes == nullptr) {
        return 0;
    }
    for (std::size_t index = 0; index < bytes->data.size(); ++index) {
        const int high = hex_digit_value(source[index * 2]);
        const int low = hex_digit_value(source[index * 2 + 1]);
        bytes->data[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_bytes_size(VM& vm) {
    BytesObject* bytes = bytes_receiver(vm, "size");
    if (bytes == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        bytes_runtime_error(vm, "bytes.size expects no arguments");
        return 0;
    }
    thread.stack.set_local(0, Value(static_cast<std::int64_t>(bytes->data.size())));
    return 1;
}

int builtin_bytes_endian(VM& vm) {
    BytesObject* bytes = bytes_receiver(vm, "endian");
    if (bytes == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        bytes_runtime_error(vm, "bytes.endian expects no arguments");
        return 0;
    }
    thread.stack.set_local(0, Value(static_cast<std::int64_t>(bytes->byte_order)));
    return 1;
}

int builtin_bytes_resize(VM& vm) {
    BytesObject* bytes = bytes_receiver(vm, "resize");
    if (bytes == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2) {
        bytes_runtime_error(vm, "bytes.resize expects 1 size");
        return 0;
    }
    std::size_t size = 0;
    if (!size_argument(vm, "resize", thread.stack.local(1), size)) {
        return 0;
    }
    bytes->data.resize(size);
    return 0;
}

int builtin_bytes_clear(VM& vm) {
    BytesObject* bytes = bytes_receiver(vm, "clear");
    if (bytes == nullptr) {
        return 0;
    }
    if (vm.current_thread()->argument_count() != 1) {
        bytes_runtime_error(vm, "bytes.clear expects no arguments");
        return 0;
    }
    bytes->data.clear();
    return 0;
}

int builtin_bytes_to_string(VM& vm) {
    BytesObject* bytes = bytes_receiver(vm, "to_string");
    if (bytes == nullptr) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        bytes_runtime_error(vm, "bytes.to_string expects no arguments");
        return 0;
    }
    const std::string_view result =
        bytes->data.empty() ? std::string_view{}
                            : std::string_view(reinterpret_cast<const char*>(bytes->data.data()), bytes->data.size());
    thread.stack.set_local(0, vm.make_string(result));
    return 1;
}

template <IntegerFormat Format> void add_integer_methods(VM& vm, ClassObject& class_value) {
    const IntegerFormatInfo& info = INTEGER_FORMATS[static_cast<std::size_t>(Format)];
    set_native_method(vm, class_value, info.read_name, builtin_bytes_read_integer<Format>, 2);
    set_native_method(vm, class_value, info.write_name, builtin_bytes_write_integer<Format>, 3);
}

template <FloatFormat Format> void add_float_methods(VM& vm, ClassObject& class_value) {
    const FloatFormatInfo& info = FLOAT_FORMATS[static_cast<std::size_t>(Format)];
    set_native_method(vm, class_value, info.read_name, builtin_bytes_read_float<Format>, 2);
    set_native_method(vm, class_value, info.write_name, builtin_bytes_write_float<Format>, 3);
}

} // namespace

void register_bytes(VM& vm) {
    const StringValue class_name = vm.make_string_value(BYTES_GLOBAL_NAME);
    auto name_root = vm.gc.root(class_name.as_value());
    Value bytes_class = Value::from_class(vm.make_class(class_name, false));
    auto class_root = vm.gc.root(bytes_class);
    ClassObject& class_value = *bytes_class.as_class();

    set_native_function(vm, class_value, "create", builtin_bytes_create, 2);
    set_native_function(vm, class_value, "from_string", builtin_bytes_from_string, 2);
    set_native_function(vm, class_value, "from_hex", builtin_bytes_from_hex, 2);
    set_native_method(vm, class_value, "size", builtin_bytes_size, 1);
    set_native_method(vm, class_value, "endian", builtin_bytes_endian, 1);
    set_native_method(vm, class_value, "resize", builtin_bytes_resize, 2);
    set_native_method(vm, class_value, "clear", builtin_bytes_clear, 1);
    set_native_method(vm, class_value, "to_string", builtin_bytes_to_string, 1);

    add_integer_methods<IntegerFormat::I8>(vm, class_value);
    add_integer_methods<IntegerFormat::I16>(vm, class_value);
    add_integer_methods<IntegerFormat::I32>(vm, class_value);
    add_integer_methods<IntegerFormat::I64>(vm, class_value);
    add_integer_methods<IntegerFormat::U8>(vm, class_value);
    add_integer_methods<IntegerFormat::U16>(vm, class_value);
    add_integer_methods<IntegerFormat::U32>(vm, class_value);
    add_float_methods<FloatFormat::F32>(vm, class_value);
    add_float_methods<FloatFormat::F64>(vm, class_value);

    class_value.set_field(vm.make_string_value("little_endian"), Value(static_cast<std::int64_t>(ByteOrder::Little)));
    class_value.set_field(vm.make_string_value("big_endian"), Value(static_cast<std::int64_t>(ByteOrder::Big)));
    class_value.set_field(vm.make_string_value("native_endian"), Value(static_cast<std::int64_t>(NATIVE_BYTE_ORDER)));
    class_value.frozen = true;
    vm.define_global(BYTES_GLOBAL_NAME, bytes_class);
}

} // namespace alang
