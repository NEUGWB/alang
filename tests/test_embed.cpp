#include "alang/embed.h"

#include "alang/debug.h"
#include "alang/vm.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace alang;

namespace {

class TemporaryFile {
public:
    TemporaryFile() : file(std::tmpfile()) { assert(file != nullptr); }

    ~TemporaryFile() { assert(std::fclose(file) == 0); }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    std::FILE* get() const noexcept { return file; }

    void provide_input(std::string_view text) {
        assert(std::fwrite(text.data(), 1, text.size(), file) == text.size());
        assert(std::fflush(file) == 0);
        assert(std::fseek(file, 0, SEEK_SET) == 0);
    }

    std::string contents() {
        assert(std::fflush(file) == 0);
        const long end = std::ftell(file);
        assert(end >= 0);
        assert(std::fseek(file, 0, SEEK_SET) == 0);
        std::string result(static_cast<std::size_t>(end), '\0');
        if (!result.empty()) {
            assert(std::fread(result.data(), 1, result.size(), file) == result.size());
        }
        assert(std::fseek(file, 0, SEEK_END) == 0);
        return result;
    }

private:
    std::FILE* file;
};

std::string read_script() {
    const std::filesystem::path path =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / "embed" / "interop.al";
    const std::string native_path = path.string();
    std::FILE* input = std::fopen(native_path.c_str(), "rb");
    assert(input != nullptr);
    std::string result;
    std::array<char, 4096> buffer{};
    for (;;) {
        const std::size_t count = std::fread(buffer.data(), 1, buffer.size(), input);
        result.append(buffer.data(), count);
        if (count != buffer.size()) {
            assert(std::ferror(input) == 0);
            break;
        }
    }
    assert(std::fclose(input) == 0);
    return result;
}

int native_double(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1 || !thread.stack.local(0).is_int()) {
        thread.set_error("native_double expects one int");
        return 0;
    }
    thread.stack.set_local(0, Value(thread.stack.local(0).as_int() * 2));
    return 1;
}

void expect_int(const Handle& value, std::int64_t expected) {
    assert(value.valid());
    assert(value.type() == ValueType::Int);
    assert(value.as_int() == expected);
}

void test_debug_io_helpers() {
    TemporaryFile input;
    TemporaryFile output;
    Debugger debugger(input.get(), output.get());
    const std::string long_line(8192, 'x');
    input.provide_input("first\r\n\n" + long_line + "\nlast");

    std::string line;
    assert(debugger.read(line) == Debugger::ReadResult::Line && line == "first");
    assert(debugger.read(line) == Debugger::ReadResult::Line && line.empty());
    assert(debugger.read(line) == Debugger::ReadResult::Line && line == long_line);
    assert(debugger.read(line) == Debugger::ReadResult::Line && line == "last");
    assert(debugger.read(line) == Debugger::ReadResult::End && line.empty());

    assert(debugger.write("(alangdb) "));
    assert(debugger.write("ready"));
    assert(output.contents() == "(alangdb) ready");
    Debugger invalid(nullptr, nullptr);
    assert(invalid.read(line) == Debugger::ReadResult::Error);
    assert(!invalid.write("text"));
}

void test_embedded_debugger_with_redirected_stdio() {
    TemporaryFile runtime_input;
    TemporaryFile runtime_output;
    TemporaryFile runtime_error;
    TemporaryFile debugger_input;
    TemporaryFile debugger_output;
    Runtime runtime;

    // An embedded host can supply streams backed by files, pipes, or another
    // C FILE implementation. Neither Runtime nor Debugger owns these streams.
    runtime.set_input(runtime_input.get());
    runtime.set_output(runtime_output.get());
    runtime.set_error_output(runtime_error.get());
    debugger_input.provide_input("b 3\nc\np value\nc\n");

    Handle chunk = runtime.compile("var value = 40\n"
                                   "value = value + 2\n"
                                   "print(value)\n");
    Debugger debugger(debugger_input.get(), debugger_output.get());
    debugger.attach(*runtime.vm().current_thread());
    const CallResult result = runtime.call(chunk);
    debugger.detach();

    assert(result);
    assert(runtime_output.contents() == "42\n");
    assert(runtime_error.contents().empty());
    const std::string debug_text = debugger_output.contents();
    assert(debug_text.find("Stopped at <dostring:1>:1 in chunk") != std::string::npos);
    assert(debug_text.find("Breakpoint set at <dostring:1>:3") != std::string::npos);
    assert(debug_text.find("Breakpoint at <dostring:1>:3 in chunk") != std::string::npos);
    assert(debug_text.find("value = 42") != std::string::npos);
}

} // namespace

int main() {
    test_debug_io_helpers();
    test_embedded_debugger_with_redirected_stdio();

    Runtime runtime;
    Handle global_value = runtime.integer(30);
    runtime.set_global("very_long_global_name", global_value);

    Handle chunk = runtime.compile(read_script());
    CallResult loaded = runtime.call(chunk);
    assert(loaded);
    assert(loaded.values.size() == 5);
    Handle add = loaded.values[0];
    Handle pair = loaded.values[1];
    Handle host_method = loaded.values[2];
    Handle fail = loaded.values[3];
    Handle counter_class = loaded.values[4];

    runtime.collect_garbage();

    CallResult sum = runtime.call(add, {runtime.integer(20), runtime.integer(22)});
    assert(sum && sum.values.size() == 1);
    expect_int(sum.values[0], 42);

    CallResult multiple = runtime.call(pair, {runtime.integer(7), runtime.integer(8)});
    assert(multiple && multiple.values.size() == 2);
    expect_int(multiple.values[0], 7);
    expect_int(multiple.values[1], 8);

    Handle counter = runtime.new_instance(counter_class);
    assert(counter && counter.is_object());
    assert(runtime.set_member(counter, "start", runtime.integer(5)));
    CallResult increased = runtime.call_method(counter, "increase_by_value", {runtime.integer(7)});
    assert(increased && increased.values.size() == 1);
    expect_int(increased.values[0], 42);

    Handle static_value = runtime.string("static value stored in GC");
    assert(runtime.set_member(counter_class, "very_long_static_field", static_value));
    Handle read_static = runtime.member(counter_class, "very_long_static_field");
    assert(read_static && read_static.as_string() == "static value stored in GC");

    Handle base = runtime.create_class("CppCreatedBaseClass");
    assert(runtime.add_method(base, "host_defined_method", host_method));
    Handle string_class = runtime.global("string");
    assert(!runtime.set_member(string_class, "host_field", runtime.integer(1)));
    assert(!runtime.add_method(string_class, "host_method", host_method));
    Handle derived = runtime.create_class("CppCreatedDerivedClass", base);
    Handle inherits = runtime.member(derived, "inherits");
    CallResult inherits_base = runtime.call(inherits, {base});
    assert(inherits_base && inherits_base.values.size() == 1 && inherits_base.values[0].as_bool());
    Handle object = runtime.new_instance(derived);
    assert(runtime.set_member(object, "start", runtime.integer(40)));
    runtime.collect_garbage();
    read_static = runtime.member(counter_class, "very_long_static_field");
    assert(read_static && read_static.as_string() == "static value stored in GC");
    CallResult inherited = runtime.call_method(object, "host_defined_method", {runtime.integer(2)});
    assert(inherited && inherited.values.size() == 1);
    expect_int(inherited.values[0], 42);

    Handle callable_class = runtime.create_class("CppCallable");
    assert(runtime.set_member(callable_class, "__call", host_method));
    Handle callable = runtime.new_instance(callable_class);
    assert(runtime.set_member(callable, "start", runtime.integer(40)));
    CallResult called_object = runtime.call(callable, {runtime.integer(2)});
    assert(called_object && called_object.values.size() == 1);
    expect_int(called_object.values[0], 42);

    Handle native = runtime.c_function(native_double, 1);
    CallResult doubled = runtime.call(native, {runtime.integer(21)});
    assert(doubled && doubled.values.size() == 1);
    expect_int(doubled.values[0], 42);

    Handle record = runtime.create_object();
    assert(record && record.is_object() && record.type() == ValueType::PlainObject);
    assert(runtime.set_member(record, "answer", runtime.integer(42)));
    expect_int(runtime.member(record, "answer"), 42);
    assert(runtime.set_member(record, "double", native));
    CallResult record_call = runtime.call_method(record, "double", {runtime.integer(21)});
    assert(record_call && record_call.values.size() == 1);
    expect_int(record_call.values[0], 42);

    CallResult frozen_record = runtime.call(runtime.global("freeze"), {record});
    assert(frozen_record && frozen_record.values.size() == 1 && frozen_record.values[0].is_object());
    assert(!runtime.set_member(record, "answer", runtime.integer(100)));
    expect_int(runtime.member(record, "answer"), 42);
    CallResult unfrozen_record = runtime.call(runtime.global("unfreeze"), {record});
    assert(unfrozen_record && unfrozen_record.values.size() == 1 && unfrozen_record.values[0].is_object());
    assert(runtime.set_member(record, "answer", runtime.integer(100)));
    expect_int(runtime.member(record, "answer"), 100);

    Handle text = runtime.string("hello");
    CallResult text_size = runtime.call_method(text, "size");
    assert(text_size && text_size.values.size() == 1);
    expect_int(text_size.values[0], 5);
    CallResult substring = runtime.call_method(text, "sub", {runtime.integer(1), runtime.integer(3)});
    assert(substring && substring.values.size() == 1);
    assert(substring.values[0].as_string() == "ell");

    Handle stored_global = runtime.global("very_long_global_name");
    expect_int(stored_global, 30);

    CallResult failed = runtime.call(fail);
    assert(!failed);
    assert(failed.error.valid());
    assert(failed.error.is_error());
    assert(!runtime.set_member(failed.error, "message", runtime.string("changed")));
    runtime.collect_garbage();
    assert(failed.error_message().find("division by zero") != std::string_view::npos);
    assert(failed.error_trace().find("stack traceback:") != std::string::npos);

    // The VM error is transferred into a rooted Handle, so one failed call
    // does not poison later independent host calls.
    CallResult after_failure = runtime.call(add, {runtime.integer(1), runtime.integer(2)});
    assert(after_failure);
    expect_int(after_failure.values[0], 3);
    return 0;
}
