#include "alang/embed.h"

#include "alang/debug.h"
#include "alang/native.h"
#include "alang/object.h"
#include "alang/vm.h"
#include "alang/array.h"
#include "stdlib/bytes.h"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

using namespace alang;

namespace {

void test_bytecode_host_api() {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("alang-embed-bytecode-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
            ".alc");
    {
        VM machine;
        Runtime runtime(machine);
        Value chunk = runtime.compile("fun make(offset) { return fun(value) { return value + offset } }\n"
                                      "return make(40)(2), 'a\\0b', -1234567890123456789, 1.5, [7, null, 9]",
            "<bytecode-host-test>");
        runtime.save_bytecode_file(chunk, path.string());
    }
    {
        VM machine;
        Runtime runtime(machine);
        Value chunk = runtime.loadfile(path.string());
        runtime.collect_garbage();
        CallResult result = runtime.call(chunk);
        assert(result && result.values().size() == 5);
        assert(result.values()[0].is_int() && result.values()[0].as_int() == 42);
        assert(result.values()[1].is_string() && result.values()[1].as_string_view() == std::string_view("a\0b", 3));
        assert(result.values()[2].is_int() && result.values()[2].as_int() == -1234567890123456789LL);
        assert(result.values()[3].is_float() && result.values()[3].as_float() == 1.5);
        const ArrayObject* array = as_array(result.values()[4]);
        assert(array != nullptr && array->elements.size() == 3);
        assert(array->at(0).as_int() == 7 && array->at(1).is_null() && array->at(2).as_int() == 9);
        assert(std::string_view(chunk.as_closure()->unit->source_name) == "<bytecode-host-test>");
    }
    std::filesystem::remove(path);

    {
        VM machine;
        CompiledUnitBuilder builder;
        FunctionPrototype& function = builder.function_prototypes.front();
        function.stack_size = 1;
        function.code = {iLoadInt(0, 42), iReturnValue(0)};
        CompiledUnit* unit = machine.pack_compiled_unit(builder);
        auto root = machine.gc.root(unit);
        Thread* thread = machine.current_thread();
        const int slot = thread->stack.size();
        thread->stack.push(machine.make_function(unit, 0));
        machine.save_bytecode_file(slot, path.string());
    }
    {
        VM machine;
        Runtime runtime(machine);
        CallResult result = runtime.call(runtime.load_bytecode_file(path.string()));
        assert(result && result.values().size() == 1 && result.values()[0].as_int() == 42);
    }
    std::filesystem::remove(path);

    {
        VM machine;
        Runtime runtime(machine);
        Value chunk = runtime.compile("var offset = 40; fun add(value) { return value + offset }; return add(2)",
            "<no-debug-host-test>", false);
        const CompiledUnit* unit = chunk.as_closure()->unit;
        assert(unit->function_prototype_count == 2);
        for (std::size_t i = 0; i < unit->function_prototype_count; ++i) {
            const RuntimeFunctionPrototype& function = unit->function_prototypes[i];
            assert(function.line_count == 0 && function.local_count == 0);
            assert(function.name[0] == '\0');
            for (std::size_t j = 0; j < function.upvalue_count; ++j) {
                assert(function.upvalues[j].name[0] == '\0');
            }
        }
        runtime.save_bytecode_file(chunk, path.string());
        CallResult result = runtime.call(chunk);
        assert(result && result.values().size() == 1 && result.values()[0].as_int() == 42);
    }
    {
        VM machine;
        Runtime runtime(machine);
        CallResult result = runtime.call(runtime.load_bytecode_file(path.string()));
        assert(result && result.values().size() == 1 && result.values()[0].as_int() == 42);
    }
    std::filesystem::remove(path);
}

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

std::filesystem::path script_path(const char* name = "interop.al") {
    return std::filesystem::path(__FILE__).parent_path() / "scripts" / "embed" / name;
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

int native_add_capture(VM& vm) {
    Thread& thread = *vm.current_thread();
    ClosureObject* closure = thread.current_closure();
    assert(closure != nullptr && closure->upvalue_count == 1);
    const Value& captured = vm.read_upvalue(*closure->upvalues[0]);
    assert(captured.is_int() && thread.argument_count() == 1 && thread.stack.local(0).is_int());
    thread.stack.set_local(0, Value(captured.as_int() + thread.stack.local(0).as_int()));
    return 1;
}

int native_throw(VM&) { throw std::runtime_error("host exception for recovery test"); }

int native_collect(VM& vm) {
    vm.gc.collect();
    return 0;
}

int native_catch_nested(VM& vm) {
    Thread& thread = *vm.current_thread();
    const Value callable = thread.stack.local(0);
    const int top = thread.stack.size();
    const int fp = thread.stack.fp;
    const int ip = thread.ip;
    const int depth = thread.call_stack.size();
    ClosureObject* closure = thread.current_closure();
    thread.stack.push(callable);
    thread.stack.push(Value(42));
    bool caught = false;
    try {
        int count = 0;
        vm.call_from_c_function(top, 1, count);
    } catch (const std::runtime_error&) {
        caught = true;
    }
    assert(caught && thread.call_stack.size() == depth);
    assert(thread.stack.size() == top && thread.stack.fp == fp && thread.ip == ip);
    assert(thread.current_closure() == closure && thread.argument_count() == 1);
    assert(thread.open_upvalues.empty());
    thread.stack.set_local(0, Value(42));
    return 1;
}

int native_catch_get(VM& vm) {
    Thread& thread = *vm.current_thread();
    const Value receiver = thread.stack.local(0);
    const int top = thread.stack.size();
    const int fp = thread.stack.fp;
    const int ip = thread.ip;
    const int depth = thread.call_stack.size();
    bool caught = false;
    try {
        Value result = Value::null();
        vm.get_member(receiver, vm.make_string("missing"), result);
    } catch (const std::runtime_error&) {
        caught = true;
    }
    assert(caught && thread.call_stack.size() == depth);
    assert(thread.stack.size() == top && thread.stack.fp == fp && thread.ip == ip);
    assert(thread.open_upvalues.empty());
    thread.stack.set_local(0, Value(42));
    return 1;
}

struct NativeBox final : ObjectInstance {
    int payload;

    NativeBox(ClassObject* class_value, int payload) : ObjectInstance(class_value), payload(payload) {}
};

int force_result_gc(VM& vm) {
    vm.gc.set_next_collection(0);
    return 0;
}

int return_arguments_with_gc(VM& vm) {
    force_result_gc(vm);
    return static_cast<int>(vm.current_thread()->argument_count());
}

int return_error_with_gc(VM& vm) {
    native_error(vm, "a native error retained only by its CallResult");
    force_result_gc(vm);
    return 0;
}

struct ThrowingTrace final : Object {
    bool enabled{false};

    void trace(GarbageCollector&) override {
        if (enabled) {
            throw std::runtime_error("collection interrupted while constructing CallResult");
        }
    }
};

void expect_int(const Value& value, std::int64_t expected) {
    assert(value.type == ValueType::Int);
    assert(value.as_int() == expected);
}

int helper_sum(VM& vm) {
    NativeCall call(vm, "native_tools.sum");
    std::int64_t sum = 0;
    for (std::size_t i = 0; i < call.argument_count(); ++i) {
        if (!call.expect_type(i, ValueType::Int)) {
            return 0;
        }
        sum += call.argument(i).as_int();
    }
    return call.return_value(Value(sum));
}

int helper_pair(VM& vm) {
    NativeCall call(vm, "native_tools.pair");
    if (!call.expect_arguments(2)) {
        return 0;
    }
    return call.return_values({call.argument(1), call.argument(0)});
}

int helper_echo(VM& vm) {
    NativeCall call(vm, "native_tools.echo");
    if (!call.expect_arguments(1) || !call.expect_type(0, ValueType::String)) {
        return 0;
    }
    return call.return_value(call.argument(0));
}

int helper_count(VM& vm) {
    NativeCall call(vm, "native_tools.count");
    if (!call.expect_arguments(0)) {
        return 0;
    }
    const Value result(call.capture(0).as_int() + 1);
    call.set_capture(0, result);
    return call.return_value(result);
}

int helper_box_create(VM& vm) {
    NativeCall call(vm, "native_tools.create");
    if (!call.expect_arguments(0)) {
        return 0;
    }
    return call.return_value(Value::from_instance(vm.allocate<NativeBox>(call.capture(0).as_class(), 40)));
}

int helper_box_add(VM& vm) {
    NativeCall call(vm, "NativeBox.add");
    if (!call.expect_arguments(2) || !call.expect_type(1, ValueType::Int)) {
        return 0;
    }
    NativeBox* box = call.instance<NativeBox>();
    if (box == nullptr) {
        return 0;
    }
    box->payload += static_cast<int>(call.argument(1).as_int());
    return call.return_value(Value(box->payload));
}

int helper_sparse_result(VM& vm) {
    NativeCall call(vm, "sparse_result");
    assert(call.argument_count() == 0 && call.argument(100).is_null());
    call.set_result(1000, Value(42));
    vm.gc.collect();
    return 1001;
}

void test_native_helpers() {
    VM machine;
    Runtime runtime(machine);
    runtime.set_global("host_collect", runtime.c_function(native_collect));
    const Value tools = runtime.create_object();
    FieldObject& owner = *tools.as_field_object();
    assert(set_native_function(machine, owner, "sum", helper_sum));
    assert(set_native_function(machine, owner, "pair", helper_pair, 2));
    assert(set_native_function(machine, owner, "echo", helper_echo, 1));
    const Value initial_count(40);
    assert(set_native_function(machine, owner, "count", helper_count, 0, &initial_count, 1));
    const Value type = runtime.create_class("NativeBox", false);
    assert(set_native_function(machine, owner, "create", helper_box_create, 0, &type, 1));
    assert(set_native_method(machine, *type.as_class(), "add", helper_box_add, 2));
    runtime.set_global("NativeBox", type);
    runtime.set_global("native_tools", tools);
    assert(runtime.freeze(tools));
    assert(!set_native_function(machine, owner, "sum", helper_pair, 2));
    assert(runtime.freeze(type));
    assert(!set_native_method(machine, *type.as_class(), "add", helper_pair, 2));
    CallResult result = runtime.call(runtime.loadfile(script_path("native_helpers.al").string()));
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error_trace().c_str());
    }
    assert(result && result.values().size() == 1 && result.values()[0].as_bool());

    CallResult sparse = runtime.call(runtime.c_function(helper_sparse_result));
    assert(sparse && sparse.values().size() == 1001);
    for (std::size_t i = 0; i < 1000; ++i) {
        assert(sparse.values()[i].is_null());
    }
    expect_int(sparse.values()[1000], 42);

    // Registration must root an unpublished owner while allocating its callable/name.
    PlainObject* temporary = machine.allocate<PlainObject>();
    machine.gc.set_next_collection(0);
    assert(set_native_function(machine, *temporary, "long_unpublished_native_function", helper_pair, 2));
    auto temporary_root = machine.gc.root(temporary);
    machine.gc.collect();
    const Value* function = temporary->find_field("long_unpublished_native_function");
    assert(function != nullptr && function->is_c_function());
    assert(runtime.call(*function, {Value(1), Value(2)}));

    ClassObject* temporary_type = machine.make_class(machine.make_string_value("TemporaryNativeType"), false);
    machine.gc.set_next_collection(0);
    assert(set_native_method(machine, *temporary_type, "long_unpublished_native_method", helper_box_add, 2));
    auto temporary_type_root = machine.gc.root(temporary_type);
    machine.gc.collect();
    assert(temporary_type->find_method("long_unpublished_native_method") != nullptr);
}

void test_array_and_object_api() {
    VM machine;
    Runtime runtime(machine);
    register_bytes(machine);
    runtime.set_global("host_collect", runtime.c_function(native_collect));
    CallResult result = runtime.call(runtime.loadfile(script_path("array_object_api.al").string()));
    if (!result) {
        std::fprintf(stderr, "%s\n", result.error_trace().c_str());
    }
    assert(result && result.values().size() == 1 && result.values()[0].as_bool());

    Value array = runtime.root_value(make_array(machine));
    ArrayObject* native_array = as_array(array);
    assert(native_array != nullptr && as_array(Value(0)) == nullptr);
    native_array->push(Value(10));
    native_array->push(runtime.string("an element held by the native array"));
    runtime.collect_garbage();
    expect_int(native_array->at(0), 10);
    assert(native_array->at(1).as_string_view() == "an element held by the native array");
    assert(runtime.set_member(array, Value(0), Value(42)));
    expect_int(native_array->at(0), 42);
    expect_int(runtime.get_member(array, Value(0)).values()[0], 42);
    assert(!runtime.get_member(array, Value(-1)));
    assert(!runtime.set_member(array, Value(2), Value(1)));
    bool out_of_range = false;
    try {
        native_array->set(2, Value(1));
    } catch (const std::out_of_range&) {
        out_of_range = true;
    }
    assert(out_of_range);
    Value bytes = runtime.root_value(make_bytes(machine, 4, ByteOrder::Big));
    assert(as_bytes(bytes) != nullptr && as_bytes(array) == nullptr);
    assert(as_bytes(bytes)->byte_order == ByteOrder::Big && as_bytes(bytes)->data.size() == 4);
    assert(as_bytes(runtime.root_value(make_bytes(machine)))->byte_order == native_byte_order());

    Value object = runtime.create_object();
    Value key = runtime.create_object();
    Value value = runtime.string("a long value retained by a fields snapshot");
    assert(runtime.assign(object, key, value));
    assert(runtime.assign(object, "null_field", Value::null()));
    assert(runtime.has_field(object, key) && runtime.has_field(object, "null_field"));
    assert(runtime.find_field(object, "null_field")->is_null());
    assert(!runtime.find_field(object, "missing"));
    assert(!runtime.has_field(Value(0), "missing"));
    Value items = runtime.field_items(object);
    Value keys = runtime.field_keys(object);
    assert(runtime.freeze(object));
    assert(!runtime.erase_field(object, key));
    assert(runtime.unfreeze(object));
    assert(runtime.erase_field(object, key));
    assert(runtime.erase_field(object, "null_field"));
    assert(!runtime.erase_field(object, "null_field"));
    runtime.release(key);
    runtime.release(value);
    runtime.release(object);
    runtime.collect_garbage();
    CallResult prepared = runtime.prepare_iterator(items);
    bool found_null = false;
    bool found_object_key = false;
    for (int i = 0; i < 2; ++i) {
        CallResult entry = runtime.iterator_next(prepared.values()[0], prepared.values()[1]);
        assert(entry && entry.values().size() == 2);
        if (entry.values()[0].is_string()) {
            assert(entry.values()[0].as_string_view() == "null_field" && entry.values()[1].is_null());
            found_null = true;
        } else {
            assert(entry.values()[0].is_plain_object());
            assert(entry.values()[1].as_string_view() == "a long value retained by a fields snapshot");
            found_object_key = true;
        }
    }
    assert(found_null && found_object_key);
    const std::size_t before_items_end = machine.gc.object_count();
    assert(runtime.iterator_next(prepared.values()[0], prepared.values()[1]).values().empty());
    assert(machine.gc.object_count() == before_items_end - 1);
    assert(runtime.call(keys).values().size() == 1);
    assert(runtime.call(keys).values().size() == 1);
    const std::size_t before_keys_end = machine.gc.object_count();
    assert(runtime.call(keys).values().empty());
    assert(machine.gc.object_count() == before_keys_end - 1);

    const Value base = runtime.create_class("FieldBase");
    const Value child = runtime.create_class("FieldChild", base);
    assert(runtime.assign(base, "inherited_field", Value(12)));
    assert(runtime.member(child, "inherited_field").has_value());
    assert(!runtime.find_field(child, "inherited_field"));
    assert(!runtime.has_field(child, "inherited_field"));
    assert(!runtime.erase_field(child, "inherited_field"));
    assert(runtime.has_field(base, "inherited_field"));
    assert(runtime.assign(child, "inherited_field", Value::null()));
    assert(runtime.find_field(child, "inherited_field")->is_null());
    assert(runtime.erase_field(child, "inherited_field"));
    expect_int(*runtime.member(child, "inherited_field"), 12);

    VM unregistered;
    assert(as_array(make_array(unregistered)) != nullptr);
    bool rejected = false;
    try {
        make_bytes(unregistered);
    } catch (const std::logic_error&) {
        rejected = true;
    }
    assert(rejected);
}

void test_runtime_gc_roots() {
    static_assert(!std::is_copy_constructible<Runtime>::value);
    static_assert(!std::is_move_constructible<Runtime>::value);

    VM machine;
    Value value_from_destroyed_runtime = Value::null();
    {
        Runtime temporary_runtime(machine);
        value_from_destroyed_runtime =
            temporary_runtime.string("a host value retained by the VM rather than its Runtime wrapper");
    }
    machine.gc.collect();
    assert(value_from_destroyed_runtime.as_string_view() ==
           "a host value retained by the VM rather than its Runtime wrapper");

    Runtime runtime(machine);
    runtime.release(value_from_destroyed_runtime);
    Value original = runtime.string("a long string stored in the garbage-collected heap");
    Value copied = original;
    runtime.collect_garbage();
    assert(copied.as_string_view() == "a long string stored in the garbage-collected heap");

    Value moved = std::move(copied);
    runtime.collect_garbage();
    assert(moved.as_string_view() == "a long string stored in the garbage-collected heap");

    Value assigned = Value::null();
    assigned = moved;
    runtime.collect_garbage();
    assert(assigned.as_string_view() == "a long string stored in the garbage-collected heap");

    std::vector<Value> values;
    for (int i = 0; i < 64; ++i) {
        values.push_back(runtime.string("another garbage-collected host value"));
    }
    runtime.collect_garbage();
    for (const Value& value : values) {
        assert(value.as_string_view() == "another garbage-collected host value");
    }

    runtime.release_all();
    Value retained_again = runtime.root_value(assigned);
    runtime.collect_garbage();
    assert(retained_again.as_string_view() == "a long string stored in the garbage-collected heap");
    runtime.release(retained_again);

    const std::size_t object_count = runtime.vm().gc.object_count();
    Value temporary = runtime.string("a unique temporary host value used to test explicit release");
    runtime.release(temporary);
    runtime.collect_garbage();
    assert(runtime.vm().gc.object_count() <= object_count);

    Value first = runtime.string("the first independently retained host value");
    Value middle = runtime.string("the middle independently retained host value");
    Value last = runtime.string("the last independently retained host value");
    runtime.release(middle);
    runtime.collect_garbage();
    assert(machine.gc.owns(first.as_object()));
    assert(!machine.gc.owns(middle.as_object()));
    assert(machine.gc.owns(last.as_object()));
    runtime.release(first);
    runtime.release(last);
    runtime.collect_garbage();
    assert(!machine.gc.owns(first.as_object()));
    assert(!machine.gc.owns(last.as_object()));
}

void test_member_key_temporary_roots() {
    VM machine;
    Runtime runtime(machine);
    const Value object = runtime.create_object();
    const char* name = "a_member_name_longer_than_fourteen_bytes";
    assert(runtime.assign(object, name, Value(42)));
    runtime.collect_garbage();
    const std::size_t baseline = machine.gc.object_count();
    for (int i = 0; i < 100; ++i) {
        machine.gc.set_next_collection(0);
        CallResult result = runtime.get_member(object, name);
        assert(result && result.values().size() == 1);
        expect_int(result.values()[0], 42);
    }
    runtime.collect_garbage();
    assert(machine.gc.object_count() == baseline);
    for (int i = 0; i < 100; ++i) {
        machine.gc.set_next_collection(0);
        assert(runtime.set_member(object, name, Value(42)));
    }
    runtime.collect_garbage();
    assert(machine.gc.object_count() == baseline);
    for (int i = 0; i < 20; ++i) {
        CallResult result = runtime.get_member(object, "another_long_name_that_does_not_exist");
        assert(result && result.values().size() == 1 && result.values()[0].is_null());
    }
    runtime.collect_garbage();
    assert(machine.gc.object_count() == baseline);
    assert(runtime.freeze(object));
    CallResult missing_on_frozen = runtime.get_member(object, "another_long_name_that_does_not_exist");
    assert(!missing_on_frozen && runtime.is_error(missing_on_frozen.error()));
}

void test_call_result_roots() {
    static_assert(!std::is_copy_constructible<CallResult>::value);
    static_assert(!std::is_copy_assignable<CallResult>::value);
    static_assert(std::is_nothrow_move_constructible<CallResult>::value);
    static_assert(!std::is_move_assignable<CallResult>::value);
    static_assert(std::is_nothrow_destructible<CallResult>::value);
    static_assert(std::is_same<decltype(std::declval<CallResult&>().values()), const std::vector<Value>&>::value);
    static_assert(std::is_same<decltype(std::declval<CallResult&>().error()), const Value&>::value);

    VM machine;
    Runtime runtime(machine);
    const Value echo = runtime.c_function(return_arguments_with_gc);
    runtime.set_global("result_echo", echo);
    runtime.release(echo);
    runtime.collect_garbage();
    const std::size_t baseline = machine.gc.object_count();

    // No GC object or root is needed for empty or scalar-only results.
    CallResult zero = runtime.call(echo);
    assert(zero && zero.succeeded() && zero.values().empty() && zero.error().is_null());
    CallResult scalars =
        runtime.call(echo, {Value::null(), Value(42), Value(1.5), Value(true), runtime.string("short")});
    assert(scalars && scalars.values().size() == 5);
    assert(machine.gc.object_count() == baseline);
    assert(machine.gc.next_collection() == 0);
    CallResult one_null = runtime.call(echo, {Value::null()});
    assert(one_null && one_null.values().size() == 1 && one_null.values()[0].is_null());

    Value shared = runtime.create_object();
    Object* shared_pointer = shared.as_object();
    std::optional<CallResult> first(runtime.call(echo, {shared, shared, Value(1)}));
    std::optional<CallResult> second(runtime.call(echo, {shared}));
    runtime.release(shared);
    const std::size_t before_first_release = machine.gc.object_count();
    const std::size_t bytes_before_first_release = machine.gc.allocated_bytes();
    first.reset(); // Remove an older root before the newer root.
    assert(machine.gc.object_count() == before_first_release - 1);
    assert(machine.gc.allocated_bytes() < bytes_before_first_release);
    runtime.release_all();
    runtime.collect_garbage();
    assert(machine.gc.owns(shared_pointer));
    assert(second->values()[0].as_object() == shared_pointer);
    const std::size_t before_second_release = machine.gc.object_count();
    second.reset();
    assert(machine.gc.object_count() == before_second_release - 1);
    runtime.collect_garbage();
    assert(!machine.gc.owns(shared_pointer));

    // Dropping a result must not remove an explicit persistent host root.
    Value persistent = runtime.create_object();
    Object* persistent_pointer = persistent.as_object();
    {
        CallResult temporary = runtime.call(echo, {persistent});
    }
    runtime.collect_garbage();
    assert(machine.gc.owns(persistent_pointer));
    runtime.release(persistent);
    runtime.collect_garbage();
    assert(!machine.gc.owns(persistent_pointer));

    // Promote a result-only value before destroying its result.
    Value promoted = runtime.create_object();
    Object* promoted_pointer = promoted.as_object();
    {
        CallResult result = runtime.call(echo, {promoted});
        runtime.release(promoted);
        runtime.collect_garbage();
        promoted = runtime.root_value(result.values()[0]);
    }
    runtime.collect_garbage();
    assert(machine.gc.owns(promoted_pointer));
    runtime.release(promoted);
    runtime.collect_garbage();
    assert(!machine.gc.owns(promoted_pointer));

    Value left = runtime.create_object();
    Value right = runtime.create_object();
    Object* left_pointer = left.as_object();
    Object* right_pointer = right.as_object();
    std::optional<CallResult> target(runtime.call(echo, {left}));
    CallResult source = runtime.call(echo, {right});
    runtime.release(left);
    runtime.release(right);
    std::optional<CallResult> moved(std::move(source));
    assert(!source && source.values().empty() && source.error().is_null());
    target.reset();
    runtime.collect_garbage();
    assert(!machine.gc.owns(left_pointer) && machine.gc.owns(right_pointer));
    assert(moved && moved->values()[0].as_object() == right_pointer);
    moved.reset();
    runtime.collect_garbage();
    assert(!machine.gc.owns(right_pointer));

    // A result may outlive the Runtime wrapper, but never its VM.
    std::optional<CallResult> surviving;
    Object* surviving_pointer = nullptr;
    {
        Runtime temporary(machine);
        Value object = temporary.create_object();
        surviving_pointer = object.as_object();
        surviving.emplace(temporary.call(echo, {object}));
        temporary.release(object);
    }
    runtime.collect_garbage();
    assert(machine.gc.owns(surviving_pointer));
    surviving.reset();
    runtime.collect_garbage();
    assert(!machine.gc.owns(surviving_pointer));

    // Reallocation moves results; resetting one entry releases a non-LIFO root.
    std::vector<std::optional<CallResult>> results;
    for (int i = 0; i < 20; ++i) {
        Value value = runtime.create_object();
        results.emplace_back(runtime.call(echo, {value}));
        runtime.release(value);
    }
    Object* erased = results[5]->values()[0].as_object();
    const std::size_t before_middle_release = machine.gc.object_count();
    results[5].reset();
    assert(machine.gc.object_count() == before_middle_release - 1);
    runtime.collect_garbage();
    assert(!machine.gc.owns(erased));
    for (const std::optional<CallResult>& result : results) {
        if (result) {
            assert(machine.gc.owns(result->values()[0].as_object()));
        }
    }
    results.clear();
    runtime.collect_garbage();
    assert(machine.gc.object_count() == baseline);
}

void test_call_result_paths() {
    VM machine;
    Runtime runtime(machine);
    runtime.set_global("force_result_gc", runtime.c_function(force_result_gc));
    CallResult loaded = runtime.call(runtime.loadfile(script_path("call_result_roots.al").string()));
    assert(loaded && loaded.values().size() == 1);
    const Value api = loaded.values()[0];
    const Value proxy = runtime.member(api, "proxy").value();
    const Value iterable = runtime.member(api, "iterable").value();
    const Value worker_function = runtime.member(api, "worker").value();
    runtime.release_all(); // api keeps these values and the CompiledUnit alive.
    runtime.collect_garbage();

    const auto check_fresh = [&](CallResult result) {
        assert(result && result.values().size() == 1);
        const Value value = result.values()[0];
        runtime.release(value);
        runtime.collect_garbage();
        assert(value.is_plain_object());
        const ValueFields& fields = value.as_plain_object()->fields;
        expect_int(*find_value_field(fields, std::string_view("value")), 42);
        assert(find_value_field(fields, std::string_view("self"))->as_object() == value.as_object());
        const Value callback = *find_value_field(fields, std::string_view("callback"));
        CallResult text = runtime.call(callback);
        assert(text && text.values()[0].as_string_view() == "a long string kept by a returned closure");
        return value.as_object();
    };
    const auto check_reclaimed = [&](Object* object) {
        runtime.collect_garbage();
        assert(!machine.gc.owns(object));
    };
    const auto check_transient = [&](auto operation) {
        Object* object = check_fresh(operation());
        check_reclaimed(object);
    };

    check_transient([&] { return runtime.call_member(api, "fresh"); });
    check_transient([&] { return runtime.call_member(proxy, "make"); });
    check_transient([&] { return runtime.get_member(proxy, "missing"); });
    check_transient([&] { return runtime.arithmetic(ArithmeticOperation::Add, proxy, Value(1)); });
    check_transient([&] { return runtime.bitwise(BitwiseOperation::And, proxy, Value(1)); });
    check_transient([&] { return runtime.unary(UnaryOperation::Negative, proxy); });
    CallResult comparison = runtime.compare(ComparisonOperation::Equal, proxy, Value(1));
    assert(comparison && comparison.values()[0].as_bool());
    CallResult assignment = runtime.set_member(proxy, "missing", Value(1));
    assert(assignment && assignment.values().empty());

    std::optional<CallResult> multiple(runtime.call_member(api, "multiple"));
    assert(*multiple && multiple->values().size() == 8);
    runtime.collect_garbage();
    assert(multiple->values()[0].is_null());
    expect_int(multiple->values()[1], 42);
    assert(multiple->values()[2].as_float() == 1.5 && multiple->values()[3].as_bool());
    assert(multiple->values()[4].as_string_view() == "short");
    Object* repeated = multiple->values()[5].as_object();
    assert(multiple->values()[6].as_object() == repeated);
    assert(runtime.call(multiple->values()[7]).values()[0].as_string_view() ==
           "a long string kept by a returned closure");
    multiple.reset();
    check_reclaimed(repeated);

    std::optional<CallResult> failure(runtime.call_member(api, "fail"));
    assert(!*failure && failure->values().empty() && runtime.is_error(failure->error()));
    assert(machine.current_thread()->error.empty());
    Object* error_pointer = failure->error().as_object();
    runtime.release_all();
    runtime.collect_garbage();
    assert(failure->error_message().find("division by zero") != std::string_view::npos);
    assert(failure->error_trace().find("call_result_roots.al") != std::string::npos);
    failure.reset();
    check_reclaimed(error_pointer);

    std::optional<CallResult> error_value(runtime.call_member(api, "error_value"));
    assert(*error_value && error_value->error().is_null() && runtime.is_error(error_value->values()[0]));
    error_pointer = error_value->values()[0].as_object();
    runtime.collect_garbage();
    assert(machine.gc.owns(error_pointer));
    error_value.reset();
    check_reclaimed(error_pointer);

    std::optional<CallResult> prepared(runtime.prepare_iterator(iterable));
    assert(*prepared && prepared->values().size() == 2);
    Object* iterator_pointer = prepared->values()[0].as_object();
    runtime.collect_garbage();
    check_transient([&] { return runtime.iterator_next(prepared->values()[0], prepared->values()[1]); });
    CallResult end = runtime.iterator_next(prepared->values()[0], prepared->values()[1]);
    assert(end && end.values().empty());
    prepared.reset();
    check_reclaimed(iterator_pointer);

    Value worker = runtime.create_thread(worker_function);
    std::optional<CallResult> yielded(runtime.run_thread(worker));
    assert(*yielded && yielded->values().size() == 1);
    Object* yielded_pointer = yielded->values()[0].as_object();
    std::optional<CallResult> returned(runtime.run_thread(worker));
    assert(*returned && returned->values().size() == 1);
    Object* returned_pointer = returned->values()[0].as_object();
    runtime.release(worker);
    runtime.collect_garbage();
    assert(machine.gc.owns(yielded_pointer) && machine.gc.owns(returned_pointer));
    yielded.reset();
    check_reclaimed(yielded_pointer);
    assert(machine.gc.owns(returned_pointer));
    returned.reset();
    check_reclaimed(returned_pointer);

    // A dead Thread and its CallResult own independent references to its Error.
    worker = runtime.create_thread(runtime.member(api, "fail").value());
    std::optional<CallResult> thread_failure(runtime.run_thread(worker));
    assert(!*thread_failure && runtime.is_error(thread_failure->error()));
    error_pointer = thread_failure->error().as_object();
    dynamic_cast<Thread*>(worker.as_instance())->clear_error();
    runtime.release(worker);
    runtime.collect_garbage();
    assert(machine.gc.owns(error_pointer) && !thread_failure->error_trace().empty());
    thread_failure.reset();
    check_reclaimed(error_pointer);
}

void test_call_result_exceptions() {
    VM machine;
    Runtime runtime(machine);
    const Value echo = runtime.c_function(return_arguments_with_gc);
    const Value fail = runtime.c_function(return_error_with_gc);
    std::optional<CallResult> native_failure(runtime.call(fail));
    assert(!*native_failure && runtime.is_error(native_failure->error()));
    Object* error_pointer = native_failure->error().as_object();
    runtime.collect_garbage();
    assert(native_failure->error_message() == "a native error retained only by its CallResult");
    native_failure.reset();
    runtime.collect_garbage();
    assert(!machine.gc.owns(error_pointer));

    ThrowingTrace* probe = machine.allocate<ThrowingTrace>();
    auto probe_root = machine.gc.root(probe);
    Value value = runtime.create_object();
    Object* pointer = value.as_object();
    runtime.release(value);
    probe->enabled = true;
    bool caught = false;
    try {
        runtime.call(echo, {value}); // GC throws during the result-object allocation.
    } catch (const std::runtime_error& error) {
        caught = std::string_view(error.what()) == "collection interrupted while constructing CallResult";
    }
    assert(caught && machine.current_thread()->stack.size() == 0);
    probe->enabled = false;
    runtime.collect_garbage();
    assert(!machine.gc.owns(pointer)); // The temporary pointer-array root was removed.
    assert(runtime.call(echo, {Value(42)}).values()[0].as_int() == 42);

    value = runtime.create_object();
    pointer = value.as_object();
    runtime.release(value);
    try {
        CallResult result = runtime.call(echo, {value});
        throw std::runtime_error("unwind a completed result");
    } catch (const std::runtime_error&) {
    }
    runtime.collect_garbage();
    assert(!machine.gc.owns(pointer));
}

void test_cpp_exception_recovery() {
    VM machine;
    Runtime runtime(machine);
    runtime.set_global("host_throw", runtime.c_function(native_throw));
    runtime.set_global("host_catch_nested", runtime.c_function(native_catch_nested, 1));
    runtime.set_global("host_catch_get", runtime.c_function(native_catch_get, 1));
    Value exports = runtime.create_object();
    runtime.set_global("exception_exports", exports);
    CallResult loaded = runtime.call(runtime.loadfile(script_path("exception_recovery.al").string()));
    assert(loaded && loaded.values().size() == 1);
    Value api = loaded.values()[0];
    Value nested = runtime.member(api, "nested").value();
    Value proxy = runtime.member(api, "proxy").value();
    Value good = runtime.c_function(native_double, 1);
    Thread& thread = *machine.current_thread();
    thread.stack.push(Value(123));

    auto expect_exception = [&](auto operation) {
        const int top = thread.stack.size();
        const int ip = thread.ip;
        bool caught = false;
        try {
            operation();
        } catch (const std::runtime_error& error) {
            caught = true;
            assert(std::string_view(error.what()) == "host exception for recovery test");
        }
        assert(caught);
        assert(machine.current_thread() == &thread && thread.state == ThreadState::Running);
        assert(thread.call_stack.empty() && thread.open_upvalues.empty());
        assert(thread.stack.size() == top && thread.stack.fp == 0 && thread.ip == ip);
        assert(thread.vararg_base == 0 && thread.vararg_count == 0 && thread.execution_depth == 0);
        assert(thread.error.empty());
        expect_int(thread.stack.at(0), 123);
        runtime.collect_garbage();
        CallResult success = runtime.call(good, {Value(21)});
        assert(success && success.values().size() == 1);
        expect_int(success.values()[0], 42);
    };

    expect_exception([&] { runtime.call(nested, {Value(42), Value(7)}); });
    Value saved = runtime.member(exports, "saved").value();
    assert(!saved.as_closure()->upvalues[0]->is_open());
    CallResult captured = runtime.call(saved);
    assert(captured && captured.values().size() == 2);
    expect_int(captured.values()[0], 42);
    expect_int(captured.values()[1], 7);

    expect_exception([&] { runtime.call_member(proxy, "run", {Value(42)}); });
    expect_exception([&] { runtime.call_member(proxy, "missing"); });
    expect_exception([&] { runtime.get_member(proxy, "a_long_missing_member"); });
    expect_exception([&] { runtime.set_member(proxy, "a_long_missing_member", Value(42)); });
    expect_exception([&] { runtime.arithmetic(ArithmeticOperation::Add, proxy, Value(2)); });
    expect_exception([&] { runtime.bitwise(BitwiseOperation::And, proxy, Value(2)); });
    expect_exception([&] { runtime.unary(UnaryOperation::Negative, proxy); });
    expect_exception([&] { runtime.compare(ComparisonOperation::Equal, proxy, Value(2)); });
    expect_exception([&] { runtime.prepare_iterator(proxy); });
    Value worker = runtime.create_thread(nested);
    expect_exception([&] { runtime.run_thread(worker, {Value(42)}); });
    auto* target = dynamic_cast<Thread*>(worker.as_instance());
    assert(target != nullptr && target->state == ThreadState::Dead);
    assert(target->call_stack.empty() && target->open_upvalues.empty() && target->stack.size() == 0);
    expect_exception([&] { runtime.call_member(api, "nested_thread", {Value(42)}); });

    for (const char* name : {"catch_nested", "catch_get"}) {
        CallResult result = runtime.call_member(api, name);
        assert(result && result.values().size() == 1);
        expect_int(result.values()[0], 42);
    }

    // Exercise the low-level host boundary independently of Runtime::call.
    thread.stack.push(nested);
    thread.stack.push(Value(42));
    expect_exception([&] { machine.call(1, 1); });
    thread.stack.truncate(1);
}

void test_member_call_consistency() {
    VM machine;
    Runtime runtime(machine);
    runtime.set_global("host_collect", runtime.c_function(native_collect));
    runtime.set_global("host_double", runtime.c_function(native_double, 1));
    CallResult loaded = runtime.call(runtime.loadfile(script_path("member_calls.al").string()));
    assert(loaded && loaded.values().size() == 1);
    const Value cases = loaded.values()[0];
    const struct {
        const char* name;
        const char* member;
        int expected;
    } successes[] = {
        {"inherited", "run", 42},
        {"overridden", "run", 43},
        {"override_object", "run", 52},
        {"plain", "run", 42},
        {"callable", "run", 42},
        {"static", "run", 42},
        {"dynamic", "run", 42},
        {"dynamic_callable", "callable", 42},
        {"inherited_get", "missing", 42},
        {"field_first", "run", 42},
        {"native", "run", 4},
        {"varargs", "run", 42},
    };
    for (const auto& entry : successes) {
        Value test = runtime.member(cases, entry.name).value();
        Value target = runtime.member(test, "target").value();
        machine.gc.set_next_collection(0);
        CallResult host = runtime.call_member(target, entry.member, {Value(2)});
        CallResult script = runtime.call_member(test, "invoke", {Value(2)});
        assert(host && script && host.values().size() == 1 && script.values().size() == 1);
        expect_int(host.values()[0], entry.expected);
        expect_int(script.values()[0], entry.expected);
    }
    const struct {
        const char* name;
        const char* member;
    } failures[] = {{"null_field", "run"}, {"invalid_call", "run"}, {"bad", "bad"}, {"fail", "fail"}};
    for (const auto& entry : failures) {
        Value test = runtime.member(cases, entry.name).value();
        Value target = runtime.member(test, "target").value();
        CallResult host = runtime.call_member(target, entry.member);
        CallResult script = runtime.call_member(test, "invoke");
        assert(!host && !script && host.error_message() == script.error_message());
    }
    runtime.collect_garbage();
    const std::size_t baseline = machine.gc.object_count();
    Value dynamic = runtime.member(runtime.member(cases, "dynamic").value(), "target").value();
    for (int i = 0; i < 100; ++i) {
        assert(runtime.call_member(dynamic, "run", {Value(2)}));
    }
    runtime.collect_garbage();
    assert(machine.gc.object_count() == baseline);
}

void test_thread_error_access() {
    VM machine;
    Runtime runtime(machine);
    runtime.set_global("host_collect", runtime.c_function(native_collect));
    CallResult loaded = runtime.call(runtime.loadfile(script_path("thread_errors.al").string()));
    assert(loaded && loaded.values().size() == 4);
    runtime.collect_garbage();
    CallResult error = runtime.call_member(loaded.values()[0], "error");
    assert(error && error.values().size() == 1 && runtime.is_error(error.values()[0]));
    assert(error.values()[0].as_instance() == loaded.values()[1].as_instance());
    auto* failure = dynamic_cast<ErrorObject*>(error.values()[0].as_instance());
    assert(failure != nullptr);
    assert(failure->trace_text().find("thread_errors.al") != std::string::npos);
    assert(failure->trace_text().find("'fail'") != std::string::npos);
    CallResult normal = runtime.call_member(loaded.values()[3], "error");
    assert(normal && normal.values().size() == 1 && normal.values()[0].is_null());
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
    VM machine;
    Runtime runtime(machine);

    // An embedded host can supply streams backed by files, pipes, or another
    // C FILE implementation. Neither Runtime nor Debugger owns these streams.
    runtime.set_input(runtime_input.get());
    runtime.set_output(runtime_output.get());
    runtime.set_error_output(runtime_error.get());
    debugger_input.provide_input("b 3\nc\np value\nc\n");

    Value chunk = runtime.compile("var value = 40\n"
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

void test_low_level_host_bridges() {
    VM machine;
    Runtime runtime(machine);

    Value captured = runtime.c_function(native_add_capture, 1, {runtime.integer(40)});
    runtime.collect_garbage();
    CallResult captured_result = runtime.call(captured, {runtime.integer(2)});
    assert(captured_result && captured_result.values().size() == 1);
    expect_int(captured_result.values()[0], 42);

    Value native_class = runtime.create_class("NativeBox");
    NativeBox* native = runtime.vm().allocate<NativeBox>(native_class.as_class(), 42);
    Value native_handle = runtime.root_value(Value::from_instance(native));
    runtime.collect_garbage();
    assert(native_handle.is_dynamic_object());
    assert(dynamic_cast<NativeBox*>(native_handle.as_instance())->payload == 42);
    VM other_machine;
    Runtime other(other_machine);
    bool rejected_foreign_value = false;
    try {
        other.root_value(native_handle);
    } catch (const std::invalid_argument&) {
        rejected_foreign_value = true;
    }
    assert(rejected_foreign_value);

    Value record = runtime.create_object();
    Value numeric_key = runtime.integer(7);
    assert(runtime.assign(record, numeric_key, runtime.string("seven")));
    assert(runtime.member(record, numeric_key)->as_string_view() == "seven");

    Value int_type = runtime.global("int").value();
    Value derived = runtime.create_class("DerivedNativeBox", native_class);
    Value derived_object = runtime.new_instance(derived);
    assert(runtime.type_of(runtime.integer(1)).as_class() == int_type.as_class());
    assert(runtime.is_instance_of(derived_object, native_class));
    assert(!runtime.is_instance_of(runtime.integer(1), native_class));
    assert(runtime.freeze(record));
    assert(!runtime.assign(record, "blocked", runtime.boolean(true)));
    assert(runtime.unfreeze(record));
    assert(runtime.assign(record, "blocked", runtime.boolean(true)));

    Value error = runtime.make_error("host error");
    assert(runtime.is_error(error));
    assert(runtime.member(error, "message")->as_string_view() == "host error");
}

void test_host_operations() {
    VM machine;
    Runtime runtime(machine);

    CallResult sum = runtime.arithmetic(ArithmeticOperation::Add, runtime.integer(40), runtime.integer(2));
    assert(sum && sum.values().size() == 1);
    expect_int(sum.values()[0], 42);
    CallResult less = runtime.compare(ComparisonOperation::Less, runtime.integer(1), runtime.integer(2));
    assert(less && less.values().size() == 1 && less.values()[0].as_bool());
    CallResult division_by_zero =
        runtime.arithmetic(ArithmeticOperation::Divide, runtime.integer(1), runtime.integer(0));
    assert(!division_by_zero && runtime.is_error(division_by_zero.error()));
    assert(division_by_zero.error_message().find("division by zero") != std::string_view::npos);

    CallResult bit_and = runtime.bitwise(BitwiseOperation::And, runtime.integer(12), runtime.integer(10));
    assert(bit_and && bit_and.values().size() == 1);
    expect_int(bit_and.values()[0], 8);
    CallResult shifted = runtime.bitwise(BitwiseOperation::ShiftLeft, runtime.integer(3), runtime.integer(4));
    assert(shifted && shifted.values().size() == 1);
    expect_int(shifted.values()[0], 48);
    CallResult negative = runtime.unary(UnaryOperation::Negative, runtime.integer(42));
    assert(negative && negative.values().size() == 1);
    expect_int(negative.values()[0], -42);
    CallResult bit_not = runtime.unary(UnaryOperation::BitwiseNot, runtime.integer(0));
    assert(bit_not && bit_not.values().size() == 1);
    expect_int(bit_not.values()[0], -1);
    CallResult logical_not = runtime.unary(UnaryOperation::LogicalNot, runtime.string(""));
    assert(logical_not && logical_not.values().size() == 1 && logical_not.values()[0].as_bool());
    CallResult invalid_bitwise = runtime.bitwise(BitwiseOperation::And, runtime.floating(1.0), runtime.integer(1));
    assert(!invalid_bitwise &&
           invalid_bitwise.error_message().find("bitwise operand must be int") != std::string_view::npos);
    CallResult add_result =
        runtime.call(runtime.compile("return fun(left, right) { return left.start + right }", "<host-arithmetic>"));
    Value add = add_result.values()[0];
    Value number_class = runtime.create_class("HostNumber");
    assert(runtime.assign(number_class, "__add", add));
    Value number = runtime.new_instance(number_class);
    assert(runtime.assign(number, "start", runtime.integer(40)));
    CallResult overloaded = runtime.arithmetic(ArithmeticOperation::Add, number, runtime.integer(2));
    assert(overloaded && overloaded.values().size() == 1);
    expect_int(overloaded.values()[0], 42);

    CallResult bitwise_loaded = runtime.call(runtime.compile(R"(
        class Bits {}
        Bits.__band = fun(left, right) { return left.value & right }
        Bits.__neg = fun(value) { return -value.value }
        Bits.__not = fun(value) { return value.value == 0 }
        return Bits
    )",
        "<host-bitwise-unary>"));
    assert(bitwise_loaded && bitwise_loaded.values().size() == 1);
    Value bits = runtime.new_instance(bitwise_loaded.values()[0]);
    assert(runtime.assign(bits, "value", runtime.integer(12)));
    CallResult overloaded_bitwise = runtime.bitwise(BitwiseOperation::And, bits, runtime.integer(10));
    assert(overloaded_bitwise && overloaded_bitwise.values().size() == 1);
    expect_int(overloaded_bitwise.values()[0], 8);
    CallResult overloaded_negative = runtime.unary(UnaryOperation::Negative, bits);
    assert(overloaded_negative && overloaded_negative.values().size() == 1);
    expect_int(overloaded_negative.values()[0], -12);
    CallResult overloaded_not = runtime.unary(UnaryOperation::LogicalNot, bits);
    assert(overloaded_not && overloaded_not.values().size() == 1 && !overloaded_not.values()[0].as_bool());

    Value named_failure = runtime.root_value(
        runtime.call(runtime.compile("return fun() { return 1 / 0 }", "<named-source>")).values()[0]);
    CallResult failed = runtime.call(named_failure);
    assert(!failed);
    assert(failed.error_trace().find("<named-source>") != std::string::npos);

    runtime.set_global("very_long_global_name", runtime.integer(30));
    Value file_chunk = runtime.loadfile(script_path().string());
    CallResult file_result = runtime.call(file_chunk);
    assert(file_result && file_result.values().size() == 5);
}

void test_language_level_member_access() {
    VM machine;
    Runtime runtime(machine);
    CallResult loaded = runtime.call(runtime.compile(R"(
        class Proxy {}
        Proxy.__get = fun(self, key) {
            if (key == 'explode') { return 1 / 0 }
            if (key == 'answer') { return self.base + 2 }
            return null
        }
        Proxy.__set = fun(self, key, value) {
            if (key == 'explode') { return 1 / 0 }
            self.last_key = key
            self.last_value = value
        }
        return Proxy
    )",
        "<host-member-access>"));
    assert(loaded && loaded.values().size() == 1);
    Value proxy = runtime.new_instance(loaded.values()[0]);
    assert(runtime.assign(proxy, "base", runtime.integer(40)));
    assert(runtime.assign(proxy, "last_key", runtime.null()));
    assert(runtime.assign(proxy, "last_value", runtime.null()));

    assert(!runtime.member(proxy, "answer"));
    CallResult answer = runtime.get_member(proxy, "answer");
    assert(answer && answer.values().size() == 1);
    expect_int(answer.values()[0], 42);

    CallResult assigned = runtime.set_member(proxy, runtime.integer(7), runtime.string("seven"));
    assert(assigned && assigned.values().empty());
    expect_int(runtime.member(proxy, "last_key").value(), 7);
    assert(runtime.member(proxy, "last_value")->as_string_view() == "seven");
    assert(!runtime.member(proxy, runtime.integer(7)));

    CallResult direct_assignment = runtime.set_member(proxy, "base", runtime.integer(41));
    assert(direct_assignment);
    expect_int(runtime.member(proxy, "base").value(), 41);

    CallResult get_failure = runtime.get_member(proxy, "explode");
    assert(!get_failure && runtime.is_error(get_failure.error()));
    assert(get_failure.error_trace().find("<host-member-access>") != std::string::npos);
    CallResult set_failure = runtime.set_member(proxy, "explode", runtime.integer(1));
    assert(!set_failure && runtime.is_error(set_failure.error()));
    assert(set_failure.error_message().find("division by zero") != std::string_view::npos);
}

void test_host_threads_and_iterators() {
    VM machine;
    Runtime runtime(machine);
    assert(runtime.is_thread(runtime.current_thread()));

    Value thread_function = runtime.root_value(runtime
            .call(runtime.compile("return fun(value) { yield value; return value + 1 }", "<host-thread>"))
            .values()[0]);
    Value thread = runtime.create_thread(thread_function);
    assert(runtime.is_thread(thread));
    CallResult yielded = runtime.run_thread(thread, {runtime.integer(41)});
    assert(yielded && yielded.values().size() == 1);
    expect_int(yielded.values()[0], 41);
    CallResult returned = runtime.run_thread(thread);
    assert(returned && returned.values().size() == 1);
    expect_int(returned.values()[0], 42);
    assert(!runtime.run_thread(thread));

    Value failing_function = runtime.root_value(
        runtime.call(runtime.compile("return fun() { return 1 / 0 }", "<host-thread-error>")).values()[0]);
    CallResult thread_failure = runtime.run_thread(runtime.create_thread(failing_function));
    assert(!thread_failure && runtime.is_error(thread_failure.error()));
    assert(thread_failure.error_trace().find("<host-thread-error>") != std::string::npos);

    CallResult iterable_result = runtime.call(runtime.compile(R"(
        class HostIterable {}
        HostIterable.__iter = fun(self) {
            var value = self.first
            return fun() {
                value = value + 1
                if (value > 2) { return }
                return value
            }
        }
        var result = new HostIterable
        result.first = 0
        return result
    )",
        "<host-iterator>"));
    Value iterable = iterable_result.values()[0];
    CallResult prepared = runtime.prepare_iterator(iterable);
    assert(prepared && prepared.values().size() == 2);
    CallResult first = runtime.iterator_next(prepared.values()[0], prepared.values()[1]);
    CallResult second = runtime.iterator_next(prepared.values()[0], prepared.values()[1]);
    CallResult end = runtime.iterator_next(prepared.values()[0], prepared.values()[1]);
    assert(first && first.values().size() == 1);
    assert(second && second.values().size() == 1);
    assert(end && end.values().empty());
    expect_int(first.values()[0], 1);
    expect_int(second.values()[0], 2);

    CallResult null_iterator_result = runtime.call(runtime.compile(R"(
        var first = true
        return fun() {
            if (first) {
                first = false
                return null
            }
            return
        }
    )"));
    Value null_iterator = null_iterator_result.values()[0];
    CallResult prepared_null = runtime.prepare_iterator(null_iterator);
    CallResult null_item = runtime.iterator_next(prepared_null.values()[0], prepared_null.values()[1]);
    CallResult null_end = runtime.iterator_next(prepared_null.values()[0], prepared_null.values()[1]);
    assert(null_item && null_item.values().size() == 1 && null_item.values()[0].is_null());
    assert(null_end && null_end.values().empty());
}

} // namespace

int main() {
    test_bytecode_host_api();
    test_native_helpers();
    test_array_and_object_api();
    test_runtime_gc_roots();
    test_call_result_roots();
    test_call_result_paths();
    test_call_result_exceptions();
    test_member_key_temporary_roots();
    test_cpp_exception_recovery();
    test_member_call_consistency();
    test_thread_error_access();
    test_debug_io_helpers();
    test_embedded_debugger_with_redirected_stdio();
    test_low_level_host_bridges();
    test_host_operations();
    test_language_level_member_access();
    test_host_threads_and_iterators();

    VM machine;
    Runtime runtime(machine);
    Value global_value = runtime.integer(30);
    runtime.set_global("very_long_global_name", global_value);

    Value chunk = runtime.compile(read_script());
    CallResult loaded = runtime.call(chunk);
    assert(loaded);
    assert(loaded.values().size() == 5);
    Value add = loaded.values()[0];
    Value pair = loaded.values()[1];
    Value host_method = loaded.values()[2];
    Value fail = loaded.values()[3];
    Value counter_class = loaded.values()[4];

    runtime.collect_garbage();

    CallResult sum = runtime.call(add, {runtime.integer(20), runtime.integer(22)});
    assert(sum && sum.values().size() == 1);
    expect_int(sum.values()[0], 42);

    CallResult multiple = runtime.call(pair, {runtime.integer(7), runtime.integer(8)});
    assert(multiple && multiple.values().size() == 2);
    expect_int(multiple.values()[0], 7);
    expect_int(multiple.values()[1], 8);

    Value counter = runtime.new_instance(counter_class);
    assert(counter.is_dynamic_object());
    assert(runtime.assign(counter, "start", runtime.integer(5)));
    CallResult increased = runtime.call_member(counter, "increase_by_value", {runtime.integer(7)});
    assert(increased && increased.values().size() == 1);
    expect_int(increased.values()[0], 42);

    Value static_value = runtime.string("static value stored in GC");
    assert(runtime.assign(counter_class, "very_long_static_field", static_value));
    std::optional<Value> read_static = runtime.member(counter_class, "very_long_static_field");
    assert(read_static && read_static->as_string_view() == "static value stored in GC");

    Value base = runtime.create_class("CppCreatedBaseClass");
    assert(runtime.set_method(base, "host_defined_method", host_method));
    Value string_class = runtime.global("string").value();
    assert(!runtime.assign(string_class, "host_field", runtime.integer(1)));
    assert(!runtime.set_method(string_class, "host_method", host_method));
    Value derived = runtime.create_class("CppCreatedDerivedClass", base);
    Value inherits = runtime.member(derived, "inherits").value();
    CallResult inherits_base = runtime.call(inherits, {base});
    assert(inherits_base && inherits_base.values().size() == 1 && inherits_base.values()[0].as_bool());
    Value object = runtime.new_instance(derived);
    assert(runtime.assign(object, "start", runtime.integer(40)));
    runtime.collect_garbage();
    read_static = runtime.member(counter_class, "very_long_static_field");
    assert(read_static && read_static->as_string_view() == "static value stored in GC");
    CallResult inherited = runtime.call_member(object, "host_defined_method", {runtime.integer(2)});
    assert(inherited && inherited.values().size() == 1);
    expect_int(inherited.values()[0], 42);

    Value callable_class = runtime.create_class("CppCallable");
    assert(runtime.assign(callable_class, "__call", host_method));
    Value callable = runtime.new_instance(callable_class);
    assert(runtime.assign(callable, "start", runtime.integer(40)));
    CallResult called_object = runtime.call(callable, {runtime.integer(2)});
    assert(called_object && called_object.values().size() == 1);
    expect_int(called_object.values()[0], 42);

    Value native = runtime.c_function(native_double, 1);
    CallResult doubled = runtime.call(native, {runtime.integer(21)});
    assert(doubled && doubled.values().size() == 1);
    expect_int(doubled.values()[0], 42);

    Value record = runtime.create_object();
    assert(record.is_dynamic_object() && record.type == ValueType::PlainObject);
    assert(runtime.assign(record, "answer", runtime.integer(42)));
    expect_int(runtime.member(record, "answer").value(), 42);
    assert(runtime.assign(record, "double", native));
    CallResult record_call = runtime.call_member(record, "double", {runtime.integer(21)});
    assert(record_call && record_call.values().size() == 1);
    expect_int(record_call.values()[0], 42);

    CallResult frozen_record = runtime.call(runtime.global("freeze").value(), {record});
    assert(frozen_record && frozen_record.values().size() == 1 && frozen_record.values()[0].is_dynamic_object());
    assert(!runtime.assign(record, "answer", runtime.integer(100)));
    expect_int(runtime.member(record, "answer").value(), 42);
    CallResult unfrozen_record = runtime.call(runtime.global("unfreeze").value(), {record});
    assert(unfrozen_record && unfrozen_record.values().size() == 1 && unfrozen_record.values()[0].is_dynamic_object());
    assert(runtime.assign(record, "answer", runtime.integer(100)));
    expect_int(runtime.member(record, "answer").value(), 100);

    Value text = runtime.string("hello");
    CallResult text_size = runtime.call_member(text, "size");
    assert(text_size && text_size.values().size() == 1);
    expect_int(text_size.values()[0], 5);
    CallResult substring = runtime.call_member(text, "sub", {runtime.integer(1), runtime.integer(3)});
    assert(substring && substring.values().size() == 1);
    assert(substring.values()[0].as_string_view() == "ell");

    Value stored_global = runtime.global("very_long_global_name").value();
    expect_int(stored_global, 30);

    CallResult failed = runtime.call(fail);
    assert(!failed);
    assert(runtime.is_error(failed.error()));
    assert(!runtime.assign(failed.error(), "message", runtime.string("changed")));
    runtime.collect_garbage();
    assert(failed.error_message().find("division by zero") != std::string_view::npos);
    assert(failed.error_trace().find("stack traceback:") != std::string::npos);

    // The VM error is retained as a host root, so one failed call
    // does not poison later independent host calls.
    CallResult after_failure = runtime.call(add, {runtime.integer(1), runtime.integer(2)});
    assert(after_failure);
    expect_int(after_failure.values()[0], 3);
    return 0;
}
