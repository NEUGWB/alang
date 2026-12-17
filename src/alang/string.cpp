#include "alang/string.h"

#include "alang/vm.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <string>

namespace alang {
namespace {

bool is_ascii_space(char character) noexcept {
    return character == ' ' || character == '\t' || character == '\n' || character == '\r' || character == '\f' ||
           character == '\v';
}

char ascii_lower(char character) noexcept {
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character + ('a' - 'A')) : character;
}

char ascii_upper(char character) noexcept {
    return character >= 'a' && character <= 'z' ? static_cast<char>(character - ('a' - 'A')) : character;
}

void string_runtime_error(VM& vm, const std::string& message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + message);
}

void add_static_string_function(VM& vm, ClassObject& class_value, const char* name, CFunction function,
    std::size_t arity) {
    Value callable = vm.make_c_function(function, arity);
    auto callable_root = vm.gc.root(callable);
    const StringValue member_name = vm.make_string_value(name);
    class_value.set_field(member_name, callable);
}

bool string_argument(const Value* arguments, std::size_t index, const char* error, std::string_view& result,
    const char*& out_error) {
    if (!arguments[index].is_string()) {
        out_error = error;
        return false;
    }
    result = arguments[index].as_string_view();
    return true;
}

Value string_position(std::size_t position) {
    if (position == std::string_view::npos ||
        position > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        return Value::null();
    }
    return Value(static_cast<std::int64_t>(position));
}

bool read_optional_start(const Value* arguments, std::size_t argument_count, std::size_t length, std::int64_t& result,
    const char*& out_error) {
    if (argument_count == 1) {
        return true;
    }
    if (!arguments[1].is_int()) {
        out_error = "string search start must be int";
        return false;
    }
    result = arguments[1].as_int();
    if (result < 0) {
        if (length > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
            out_error = "string size does not fit in int";
            return false;
        }
        result += static_cast<std::int64_t>(length);
    }
    return true;
}

int builtin_string_concat(VM& vm) {
    Thread& thread = *vm.current_thread();
    std::size_t total_size = 0;
    for (std::size_t index = 0; index < thread.argument_count(); ++index) {
        const Value& argument = thread.stack.local(static_cast<int>(index));
        if (!argument.is_string()) {
            string_runtime_error(vm, "string.concat arguments must be string");
            return 0;
        }
        if (argument.as_string_view().size() > std::numeric_limits<std::size_t>::max() - total_size) {
            string_runtime_error(vm, "string.concat result is too large");
            return 0;
        }
        total_size += argument.as_string_view().size();
    }

    std::string result;
    result.reserve(total_size);
    for (std::size_t index = 0; index < thread.argument_count(); ++index) {
        result.append(thread.stack.local(static_cast<int>(index)).as_string_view());
    }
    thread.stack.set_local(0, vm.make_string(result));
    return 1;
}

int builtin_string_join(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 2) {
        string_runtime_error(vm, "string.join expects a separator and an iterable");
        return 0;
    }
    const Value separator_value = thread.stack.local(0);
    const Value values_value = thread.stack.local(1);
    if (!separator_value.is_string()) {
        string_runtime_error(vm, "string.join separator must be string");
        return 0;
    }

    const std::string_view separator = separator_value.as_string_view();
    Value iterator = Value::null();
    Value callable = Value::null();
    if (!vm.prepare_iterator(values_value, iterator, callable)) {
        return 0;
    }
    auto iterator_root = vm.gc.root(iterator);
    auto callable_root = vm.gc.root(callable);

    std::string result;
    bool has_value = false;
    const int saved_top = thread.stack.size();
    while (true) {
        const int function_slot = thread.stack.size();
        thread.stack.push(callable);
        int argument_count = 0;
        if (!iterator.is_function()) {
            thread.stack.push(iterator);
            argument_count = 1;
        }

        int result_count = 0;
        if (!vm.call_from_c_function(function_slot, argument_count, result_count)) {
            thread.stack.truncate(saved_top);
            return 0;
        }
        if (result_count == 0) {
            thread.stack.truncate(saved_top);
            break;
        }
        const Value& value = thread.stack.at(function_slot);
        if (!value.is_string()) {
            thread.stack.truncate(saved_top);
            string_runtime_error(vm, "string.join iterable values must be string");
            return 0;
        }
        if (has_value) {
            result.append(separator);
        }
        result.append(value.as_string_view());
        has_value = true;
        thread.stack.truncate(saved_top);
    }

    thread.stack.set_local(0, vm.make_string(result));
    return 1;
}

int builtin_string_format(VM& vm) {
    Thread& thread = *vm.current_thread();
    const std::size_t argument_count = thread.argument_count();
    if (argument_count == 0 || !thread.stack.local(0).is_string()) {
        string_runtime_error(vm, "string.format first argument must be string");
        return 0;
    }

    const Value format_value = thread.stack.local(0);
    const std::string_view format = format_value.as_string_view();
    std::string result;
    result.reserve(format.size());

    for (std::size_t offset = 0; offset < format.size();) {
        const char character = format[offset];
        if (character == '{') {
            if (offset + 1 < format.size() && format[offset + 1] == '{') {
                result.push_back('{');
                offset += 2;
                continue;
            }
            const std::size_t close = format.find('}', offset + 1);
            if (close == std::string_view::npos) {
                result.append(format.substr(offset));
                break;
            }
            const std::string_view field = format.substr(offset + 1, close - offset - 1);
            std::size_t value_index = 0;
            bool valid_index = !field.empty();
            for (const char digit : field) {
                if (digit < '0' || digit > '9') {
                    valid_index = false;
                    break;
                }
            }
            if (valid_index) {
                const auto converted = std::from_chars(field.data(), field.data() + field.size(), value_index);
                if (converted.ec != std::errc{} || converted.ptr != field.data() + field.size()) {
                    valid_index = false;
                }
            }
            if (!valid_index || value_index >= argument_count - 1) {
                result += "null";
            } else {
                result += print_text(thread.stack.local(static_cast<int>(value_index + 1)));
            }
            offset = close + 1;
            continue;
        }
        if (character == '}') {
            if (offset + 1 < format.size() && format[offset + 1] == '}') {
                result.push_back('}');
                offset += 2;
                continue;
            }
            result.push_back('}');
            ++offset;
            continue;
        }
        result.push_back(character);
        ++offset;
    }

    thread.stack.set_local(0, vm.make_string(result));
    return 1;
}

int builtin_string_from(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        string_runtime_error(vm, "string.from expects 1 argument");
        return 0;
    }
    const Value argument = thread.stack.local(0);
    if (argument.is_string()) {
        return 1;
    }
    thread.stack.set_local(0, vm.make_string(print_text(argument)));
    return 1;
}

int builtin_string_split_next(VM& vm) {
    Thread& thread = *vm.current_thread();
    ClosureObject* closure = thread.current_closure();
    if (closure == nullptr || !closure->is_c_function() || closure->upvalue_count != 3) {
        string_runtime_error(vm, "string.split iterator state is invalid");
        return 0;
    }

    const Value& source_value = vm.read_upvalue(*closure->upvalues[0]);
    const Value& separator_value = vm.read_upvalue(*closure->upvalues[1]);
    const Value& offset_value = vm.read_upvalue(*closure->upvalues[2]);
    if (!source_value.is_string() || (!separator_value.is_null() && !separator_value.is_string()) ||
        !offset_value.is_int()) {
        string_runtime_error(vm, "string.split iterator state is invalid");
        return 0;
    }

    const std::int64_t stored_offset = offset_value.as_int();
    if (stored_offset < 0) {
        return 0;
    }
    const std::string_view source = source_value.as_string_view();
    const std::uint64_t unsigned_offset = static_cast<std::uint64_t>(stored_offset);
    if (unsigned_offset > source.size()) {
        string_runtime_error(vm, "string.split iterator state is invalid");
        return 0;
    }
    std::size_t offset = static_cast<std::size_t>(unsigned_offset);

    if (separator_value.is_null()) {
        while (offset < source.size() && is_ascii_space(source[offset])) {
            ++offset;
        }
        if (offset == source.size()) {
            vm.write_upvalue(*closure->upvalues[2], Value(static_cast<std::int64_t>(-1)));
            return 0;
        }
        const std::size_t first = offset;
        while (offset < source.size() && !is_ascii_space(source[offset])) {
            ++offset;
        }
        vm.write_upvalue(*closure->upvalues[2], Value(static_cast<std::int64_t>(offset)));
        thread.stack.set_local(0, vm.make_string(source.substr(first, offset - first)));
        return 1;
    }

    const std::string_view separator = separator_value.as_string_view();
    const std::size_t match = source.find(separator, offset);
    if (match == std::string_view::npos) {
        vm.write_upvalue(*closure->upvalues[2], Value(static_cast<std::int64_t>(-1)));
        thread.stack.set_local(0, vm.make_string(source.substr(offset)));
        return 1;
    }
    vm.write_upvalue(*closure->upvalues[2], Value(static_cast<std::int64_t>(match + separator.size())));
    thread.stack.set_local(0, vm.make_string(source.substr(offset, match - offset)));
    return 1;
}

Value string_sub_member(VM& vm, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count < 1 || argument_count > 2) {
        out_error = "string.sub expects 1 or 2 arguments";
        return Value::null();
    }
    if (!arguments[0].is_int() || (argument_count == 2 && !arguments[1].is_int())) {
        out_error = "string.sub indices must be int";
        return Value::null();
    }

    const Value receiver_copy = receiver;
    const std::string_view string = receiver_copy.as_string_view();
    if (string.size() > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        out_error = "string size does not fit in int";
        return Value::null();
    }
    const std::int64_t length = static_cast<std::int64_t>(string.size());
    const auto relative_index = [length](std::int64_t index) noexcept { return index < 0 ? length + index : index; };

    std::int64_t first = relative_index(arguments[0].as_int());
    std::int64_t last = argument_count == 2 ? relative_index(arguments[1].as_int()) : length - 1;
    if (first < 0)
        first = 0;
    if (last >= length)
        last = length - 1;

    out_error = nullptr;
    if (first > last || last < 0 || first >= length) {
        return vm.make_string("");
    }
    const std::size_t offset = static_cast<std::size_t>(first);
    const std::size_t count = static_cast<std::size_t>(last - first + 1);
    return vm.make_string(string.substr(offset, count));
}

Value string_find_member(VM&, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count < 1 || argument_count > 2) {
        out_error = "string.find expects 1 or 2 arguments";
        return Value::null();
    }
    std::string_view needle;
    if (!string_argument(arguments, 0, "string.find needle must be string", needle, out_error)) {
        return Value::null();
    }
    const std::string_view string = receiver.as_string_view();
    std::int64_t start = 0;
    if (!read_optional_start(arguments, argument_count, string.size(), start, out_error)) {
        return Value::null();
    }
    out_error = nullptr;
    if (start < 0 || static_cast<std::uint64_t>(start) > string.size()) {
        return Value::null();
    }
    return string_position(string.find(needle, static_cast<std::size_t>(start)));
}

Value string_rfind_member(VM&, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count < 1 || argument_count > 2) {
        out_error = "string.rfind expects 1 or 2 arguments";
        return Value::null();
    }
    std::string_view needle;
    if (!string_argument(arguments, 0, "string.rfind needle must be string", needle, out_error)) {
        return Value::null();
    }
    const std::string_view string = receiver.as_string_view();
    std::int64_t start = static_cast<std::int64_t>(std::min(string.size(),
        static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())));
    if (!read_optional_start(arguments, argument_count, string.size(), start, out_error)) {
        return Value::null();
    }
    out_error = nullptr;
    if (start < 0) {
        return Value::null();
    }
    const std::size_t position =
        static_cast<std::uint64_t>(start) > string.size() ? string.size() : static_cast<std::size_t>(start);
    return string_position(string.rfind(needle, position));
}

Value string_replace_member(VM& vm, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count < 2 || argument_count > 3) {
        out_error = "string.replace expects 2 or 3 arguments";
        return Value::null();
    }
    if (!arguments[0].is_string() || !arguments[1].is_string()) {
        out_error = "string.replace old and replacement values must be string";
        return Value::null();
    }
    std::size_t limit = std::numeric_limits<std::size_t>::max();
    if (argument_count == 3) {
        if (!arguments[2].is_int() || arguments[2].as_int() < 0) {
            out_error = "string.replace count must be a non-negative int";
            return Value::null();
        }
        const std::uint64_t count = static_cast<std::uint64_t>(arguments[2].as_int());
        limit = count > std::numeric_limits<std::size_t>::max() ? std::numeric_limits<std::size_t>::max()
                                                                : static_cast<std::size_t>(count);
    }

    const Value receiver_copy = receiver;
    const Value old_copy = arguments[0];
    const Value replacement_copy = arguments[1];
    const std::string_view string = receiver_copy.as_string_view();
    const std::string_view old = old_copy.as_string_view();
    const std::string_view replacement = replacement_copy.as_string_view();
    out_error = nullptr;
    if (limit == 0) {
        return receiver_copy;
    }

    std::string result;
    if (old.empty()) {
        const std::size_t replacement_count = std::min(limit, string.size() + 1);
        if (replacement.size() != 0 &&
            replacement_count > (std::numeric_limits<std::size_t>::max() - string.size()) / replacement.size()) {
            out_error = "string.replace result is too large";
            return Value::null();
        }
        result.reserve(string.size() + replacement_count * replacement.size());
        for (std::size_t position = 0; position <= string.size(); ++position) {
            if (position < replacement_count) {
                result.append(replacement);
            }
            if (position < string.size()) {
                result.push_back(string[position]);
            }
        }
        return vm.make_string(result);
    }

    std::size_t offset = 0;
    std::size_t replaced = 0;
    while (replaced < limit) {
        const std::size_t match = string.find(old, offset);
        if (match == std::string_view::npos) {
            break;
        }
        result.append(string.substr(offset, match - offset));
        result.append(replacement);
        offset = match + old.size();
        ++replaced;
    }
    if (replaced == 0) {
        return receiver_copy;
    }
    result.append(string.substr(offset));
    return vm.make_string(result);
}

Value string_split_member(VM& vm, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count > 1) {
        out_error = "string.split expects 0 or 1 arguments";
        return Value::null();
    }
    if (argument_count == 1 && !arguments[0].is_string()) {
        out_error = "string.split separator must be string";
        return Value::null();
    }

    const Value receiver_copy = receiver;
    const Value separator_copy = argument_count == 1 ? arguments[0] : Value::null();
    const std::string_view string = receiver_copy.as_string_view();
    const std::string_view separator = argument_count == 1 ? separator_copy.as_string_view() : std::string_view{};
    if (argument_count == 1 && separator.empty()) {
        out_error = "string.split separator cannot be empty";
        return Value::null();
    }

    if (string.size() > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        out_error = "string size does not fit in int";
        return Value::null();
    }
    const Value captures[] = {
        receiver_copy,
        separator_copy,
        Value(static_cast<std::int64_t>(0)),
    };
    out_error = nullptr;
    return vm.make_c_function(builtin_string_split_next, 0, captures, 3);
}

Value string_starts_with_member(VM&, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count != 1 || !arguments[0].is_string()) {
        out_error = "string.starts_with expects 1 string argument";
        return Value::null();
    }
    const std::string_view string = receiver.as_string_view();
    const std::string_view prefix = arguments[0].as_string_view();
    out_error = nullptr;
    return Value(string.size() >= prefix.size() && string.substr(0, prefix.size()) == prefix);
}

Value string_ends_with_member(VM&, const Value& receiver, const Value* arguments, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count != 1 || !arguments[0].is_string()) {
        out_error = "string.ends_with expects 1 string argument";
        return Value::null();
    }
    const std::string_view string = receiver.as_string_view();
    const std::string_view suffix = arguments[0].as_string_view();
    out_error = nullptr;
    return Value(string.size() >= suffix.size() && string.substr(string.size() - suffix.size()) == suffix);
}

Value string_lower_member(VM& vm, const Value& receiver, const Value*, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count != 0) {
        out_error = "string.lower expects no arguments";
        return Value::null();
    }
    const std::string_view string = receiver.as_string_view();
    std::string result(string);
    bool changed = false;
    for (char& character : result) {
        const char converted = ascii_lower(character);
        changed = changed || converted != character;
        character = converted;
    }
    out_error = nullptr;
    return changed ? vm.make_string(result) : receiver;
}

Value string_upper_member(VM& vm, const Value& receiver, const Value*, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count != 0) {
        out_error = "string.upper expects no arguments";
        return Value::null();
    }
    const std::string_view string = receiver.as_string_view();
    std::string result(string);
    bool changed = false;
    for (char& character : result) {
        const char converted = ascii_upper(character);
        changed = changed || converted != character;
        character = converted;
    }
    out_error = nullptr;
    return changed ? vm.make_string(result) : receiver;
}

Value string_trim_member(VM& vm, const Value& receiver, const Value*, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count != 0) {
        out_error = "string.trim expects no arguments";
        return Value::null();
    }
    const std::string_view string = receiver.as_string_view();
    std::size_t first = 0;
    while (first < string.size() && is_ascii_space(string[first])) {
        ++first;
    }
    std::size_t last = string.size();
    while (last > first && is_ascii_space(string[last - 1])) {
        --last;
    }
    out_error = nullptr;
    return first == 0 && last == string.size() ? receiver : vm.make_string(string.substr(first, last - first));
}

Value string_to_number_member(VM&, const Value& receiver, const Value*, std::size_t argument_count,
    const char*& out_error) {
    if (argument_count != 0) {
        out_error = "string.to_number expects no arguments";
        return Value::null();
    }

    std::string_view string = receiver.as_string_view();
    while (!string.empty() && is_ascii_space(string.front())) {
        string.remove_prefix(1);
    }
    while (!string.empty() && is_ascii_space(string.back())) {
        string.remove_suffix(1);
    }
    out_error = nullptr;
    if (string.empty()) {
        return Value::null();
    }

    std::size_t offset = 0;
    if (string[offset] == '+' || string[offset] == '-') {
        ++offset;
    }
    if (offset == string.size()) {
        return Value::null();
    }

    bool has_decimal = false;
    bool previous_digit = false;
    for (std::size_t index = offset; index < string.size(); ++index) {
        const char character = string[index];
        if (character >= '0' && character <= '9') {
            previous_digit = true;
            continue;
        }
        if (character == '_' && previous_digit && index + 1 < string.size() && string[index + 1] >= '0' &&
            string[index + 1] <= '9') {
            previous_digit = false;
            continue;
        }
        if (character == '.' && !has_decimal && previous_digit && index + 1 < string.size() &&
            string[index + 1] >= '0' && string[index + 1] <= '9') {
            has_decimal = true;
            previous_digit = false;
            continue;
        }
        return Value::null();
    }
    if (!previous_digit) {
        return Value::null();
    }

    std::string normalized;
    normalized.reserve(string.size());
    for (const char character : string) {
        if (character != '_') {
            normalized.push_back(character);
        }
    }

    if (!has_decimal) {
        std::int64_t integer = 0;
        const char* first = normalized.data();
        if (*first == '+') {
            ++first;
        }
        const auto converted = std::from_chars(first, normalized.data() + normalized.size(), integer);
        if (converted.ec != std::errc{} || converted.ptr != normalized.data() + normalized.size()) {
            return Value::null();
        }
        return Value(integer);
    }

    double floating = 0.0;
    const char* first = normalized.data();
    if (*first == '+') {
        ++first;
    }
    const auto converted = std::from_chars(first, normalized.data() + normalized.size(), floating);
    if (converted.ec != std::errc{} || converted.ptr != normalized.data() + normalized.size()) {
        return Value::null();
    }
    return Value(floating);
}

using StringMethod = Value (*)(VM&, const Value&, const Value*, std::size_t, const char*&);

template <StringMethod method> int builtin_string_method(VM& vm) {
    Thread& thread = *vm.current_thread();
    const std::size_t argument_count = thread.argument_count();
    if (argument_count == 0 || !thread.stack.local(0).is_string()) {
        string_runtime_error(vm, "string method receiver must be string");
        return 0;
    }

    const Value receiver = thread.stack.local(0);
    const std::size_t explicit_count = argument_count - 1;
    const Value* arguments = explicit_count == 0 ? nullptr : &thread.stack.local(1);
    const char* error = nullptr;
    const Value result = method(vm, receiver, arguments, explicit_count, error);
    if (error != nullptr) {
        string_runtime_error(vm, error);
        return 0;
    }
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_string_size(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1 || !thread.stack.local(0).is_string()) {
        string_runtime_error(vm, "string.size expects no arguments");
        return 0;
    }

    const std::size_t size = thread.stack.local(0).as_string_view().size();
    if (size > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        string_runtime_error(vm, "string size does not fit in int");
        return 0;
    }
    thread.stack.set_local(0, Value(static_cast<std::int64_t>(size)));
    return 1;
}

void add_string_method(VM& vm, ClassObject& class_value, const char* name, CFunction method) {
    Value callable = vm.make_c_function(method);
    auto callable_root = vm.gc.root(callable);
    class_value.add_method(vm.make_string_value(name), callable.as_closure());
}

} // namespace

void register_string(VM& vm) {
    const StringValue class_name = vm.make_string_value(STRING_GLOBAL_NAME);
    auto name_root = vm.gc.root(class_name.as_value());
    Value string_class = Value::from_class(vm.make_class(class_name, false));
    auto class_root = vm.gc.root(string_class);
    vm.string_class = string_class.as_class();
    ClassObject& class_value = *string_class.as_class();
    add_static_string_function(vm, class_value, "concat", builtin_string_concat, 0);
    add_static_string_function(vm, class_value, "join", builtin_string_join, 2);
    add_static_string_function(vm, class_value, "format", builtin_string_format, 1);
    add_static_string_function(vm, class_value, "from", builtin_string_from, 1);
    add_string_method(vm, class_value, "size", builtin_string_size);
    add_string_method(vm, class_value, "sub", builtin_string_method<string_sub_member>);
    add_string_method(vm, class_value, "find", builtin_string_method<string_find_member>);
    add_string_method(vm, class_value, "rfind", builtin_string_method<string_rfind_member>);
    add_string_method(vm, class_value, "replace", builtin_string_method<string_replace_member>);
    add_string_method(vm, class_value, "split", builtin_string_method<string_split_member>);
    add_string_method(vm, class_value, "starts_with", builtin_string_method<string_starts_with_member>);
    add_string_method(vm, class_value, "ends_with", builtin_string_method<string_ends_with_member>);
    add_string_method(vm, class_value, "lower", builtin_string_method<string_lower_member>);
    add_string_method(vm, class_value, "upper", builtin_string_method<string_upper_member>);
    add_string_method(vm, class_value, "trim", builtin_string_method<string_trim_member>);
    add_string_method(vm, class_value, "to_number", builtin_string_method<string_to_number_member>);
    class_value.frozen = true;
    vm.define_global(STRING_GLOBAL_NAME, string_class);
}

} // namespace alang
