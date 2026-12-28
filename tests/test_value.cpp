#include "alang/vm.h"
#include "alang/slot_buffer_object.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>

using namespace alang;

static int noop_c_function(VM&) { return 0; }

static Value make_test_function(VM& vm, std::size_t arity = 0) {
    CompiledUnitBuilder builder;
    builder.function_prototypes.front().arity = arity;
    builder.function_prototypes.front().code = {iReturnValues(0, 0)};
    CompiledUnit* unit = vm.pack_compiled_unit(builder);
    auto unit_root = vm.gc.root(unit);
    return vm.make_function(unit, 0);
}

static void test_value_type_flags() {
    VM vm;
    vm.gc.collect();
    const std::size_t permanent_objects = vm.gc.object_count();
    Stack& stack = vm.current_thread()->stack;
    const auto check = [&stack](Value value, ValueType type, bool gc_object) {
        assert(value.type == type);
        assert(value.is_gc_object() == gc_object);
        stack.push(value);
    };

    check(Value::null(), ValueType::Null, false);
    check(Value(true), ValueType::Bool, false);
    check(Value(std::numeric_limits<std::int64_t>::max()), ValueType::Int, false);
    check(Value(1.5), ValueType::Float, false);
    check(vm.make_string("12345678901234"), ValueType::ShortString, false);
    check(vm.make_string("123456789012345"), ValueType::String, true);
    check(vm.make_string(std::string_view("a\0b", 3)), ValueType::String, true);
    check(make_test_function(vm), ValueType::Function, true);
    check(vm.make_c_function(noop_c_function), ValueType::CFunction, true);
    ClassObject* class_value = vm.allocate<ClassObject>("Flags");
    check(Value::from_class(class_value), ValueType::Class, true);
    check(Value::from_instance(vm.allocate<ObjectInstance>(class_value)), ValueType::Object, true);
    check(Value::from_plain_object(vm.allocate<PlainObject>()), ValueType::PlainObject, true);

    vm.gc.collect();
    for (const Value& left : stack) {
        const bool left_number = left.is_int() || left.is_float();
        assert(is_number_type(left.type) == left_number);
        if (left.is_gc_object()) {
            assert(vm.gc.owns(left.as_object()));
        }
        for (const Value& right : stack) {
            const bool right_number = right.is_int() || right.is_float();
            assert(both_number_types(left.type, right.type) == (left_number && right_number));
        }
    }
    assert(vm.gc.object_count() == permanent_objects + 8);
    stack.truncate(0);
    vm.gc.collect();
    assert(vm.gc.object_count() == permanent_objects);
}

static void test_pointer_width_storage() {
    VM vm;
    PlainObject* object = vm.allocate<PlainObject>();
    const Value original = Value::from_plain_object(object);
    auto object_root = vm.gc.root(original);
    Value copy = original;
    // Pointer reads, equality, hashing and GC must ignore the remaining payload.
    std::memset(copy.payload + sizeof(Object*), 0xa5, Value::PAYLOAD_SIZE - sizeof(Object*));
    assert(copy.as_object() == object);
    assert(ValueEqual{}(original, copy));
    assert(ValueHash{}(original) == ValueHash{}(copy));
    object->set_field(original, copy);
    assert(object->find_field(copy)->as_object() == object);

    constexpr std::int64_t wide = (std::int64_t{1} << 32) + 1;
    const Value large(wide);
    const Value maximum(std::numeric_limits<std::int64_t>::max());
    const Value minimum(std::numeric_limits<std::int64_t>::min());
    assert(large.as_int() == wide);
    assert(maximum.as_int() == std::numeric_limits<std::int64_t>::max());
    assert(minimum.as_int() == std::numeric_limits<std::int64_t>::min());
    object->set_field(Value(1), Value(false));
    object->set_field(large, Value(true));
    assert(!object->find_field(Value(1))->as_bool());
    assert(object->find_field(large)->as_bool());

    const Value captures[] = {copy, large, vm.make_string("pointer width captured string")};
    const Value function = vm.make_c_function(noop_c_function, 0, captures, 3);
    auto function_root = vm.gc.root(function);
    ClosureObject* closure = function.as_closure();
    assert(function.as_c_function() == noop_c_function);
    assert(closure->gc_size == sizeof(ClosureObject) + 2 * sizeof(UpvalueObject*));
    vm.gc.collect();
    assert(vm.read_upvalue(*closure->upvalues[0]).as_object() == object);
    assert(vm.read_upvalue(*closure->upvalues[1]).as_int() == wide);
    assert(vm.read_upvalue(*closure->upvalues[2]).as_string_view() == "pointer width captured string");
}

static void test_gc_allocation_lifetime() {
    struct CheckedObject final : Object {
        explicit CheckedObject(int& destroyed) : destroyed(destroyed) {}
        ~CheckedObject() override { ++destroyed; }
        int& destroyed;
    };
    struct CheckedExtraObject final : Object {
        explicit CheckedExtraObject(int& destroyed) : destroyed(destroyed) {}
        ~CheckedExtraObject() override { ++destroyed; }
        int& destroyed;
        char data[1];
    };
    struct ThrowingObject final : Object {
        ThrowingObject() { throw std::runtime_error("constructor failed"); }
    };

    VM vm;
    vm.gc.collect();
    const std::size_t initial_count = vm.gc.object_count();
    const std::size_t initial_bytes = vm.gc.allocated_bytes();
    int destroyed = 0;
    vm.allocate<CheckedObject>(destroyed);
    CheckedExtraObject* extra = vm.allocate_extra<CheckedExtraObject>(16, destroyed);
    assert(extra->gc_size == sizeof(CheckedExtraObject) + 16);
    try {
        vm.allocate<ThrowingObject>();
        assert(false);
    } catch (const std::runtime_error&) {
        assert(vm.gc.object_count() == initial_count + 2);
    }
    try {
        vm.allocate_extra<ThrowingObject>(16);
        assert(false);
    } catch (const std::runtime_error&) {
        assert(vm.gc.object_count() == initial_count + 2);
    }
    vm.gc.collect();
    assert(destroyed == 2);
    assert(vm.gc.object_count() == initial_count);
    assert(vm.gc.allocated_bytes() == initial_bytes);
}

static void test_gc_slot_buffers() {
    VM vm;
    vm.gc.collect();
    const std::size_t initial_count = vm.gc.object_count();
    std::array<Object*, 96> objects{};
    for (Object*& object : objects) {
        object = vm.allocate<PlainObject>();
    }

    {
        auto roots = vm.gc.root(objects.data(), objects.size());
        {
            auto nested_roots = vm.gc.root(objects.data(), 24);
            vm.gc.collect();
        }
        vm.gc.collect();
        assert(vm.gc.object_count() == initial_count + objects.size());
        for (Object* object : objects) {
            assert(vm.gc.owns(object));
        }
    }

    vm.gc.collect();
    assert(vm.gc.object_count() == initial_count);
    for (Object* object : objects) {
        assert(!vm.gc.owns(object));
    }
}

static void test_gc_value_roots() {
    VM vm;
    auto* plain = vm.allocate<PlainObject>();
    auto* linked = vm.allocate_extra<SlotBufferObject<Value>>(0, 1);
    linked->push_back(Value(42));
    const Value values[] = {
        Value::from_plain_object(plain), Value::null(), Value::from_gc_object(linked),
        Value::from_gc_object(linked), Value(7),
    };

    {
        auto roots = vm.gc.root(values, 5);
        assert(linked->root_count == 2);
        {
            auto nested_roots = vm.gc.root(values + 2, 2);
            assert(linked->root_count == 4);
            vm.gc.release_linked(linked);
            vm.gc.collect();
            assert(vm.gc.owns(plain) && vm.gc.owns(linked));
        }
        assert(linked->root_count == 2);
    }
    assert(linked->root_count == 0);
    vm.gc.release_linked(linked);
    vm.gc.collect();
    assert(!vm.gc.owns(plain) && !vm.gc.owns(linked));
}

static void test_value_map() {
    VM vm;
    PlainObject* object = vm.allocate<PlainObject>();
    auto object_root = vm.gc.root(object);
    assert(object->fields.empty());
    assert(object->fields.storage() == nullptr);

    object->set_field(vm.make_string("alpha"), Value(1));
    auto* first_storage = object->fields.storage();
    assert(first_storage != nullptr && vm.gc.owns(first_storage));
    const Value heap_alpha = Value::from_string(vm.allocate_extra<StringObject>(5, std::string_view("alpha")));
    assert(object->find_field(heap_alpha)->as_int() == 1);
    object->set_field(heap_alpha, Value(2));
    assert(object->fields.size() == 1);
    assert(object->find_field("alpha")->as_int() == 2);

    object->set_field(Value(true), Value(3));
    object->set_field(Value(1), Value(4));
    object->set_field(Value(1.0), Value(5));
    object->set_field(Value(0.0), Value(6));
    object->set_field(Value(-0.0), Value(7));
    const Value nan1(std::numeric_limits<double>::quiet_NaN());
    const Value nan2(std::numeric_limits<double>::signaling_NaN());
    object->set_field(nan1, Value(8));
    assert(object->fields.size() == 6);
    assert(object->find_field(Value(true))->as_int() == 3);
    assert(object->find_field(Value(1))->as_int() == 4);
    assert(object->find_field(Value(1.0))->as_int() == 5);
    assert(object->find_field(Value(0.0))->as_int() == 7);
    assert(object->find_field(nan2)->as_int() == 8);

    // Force collection while a new key and value are only held by the caller.
    for (int i = 0; i < 377; ++i) {
        object->set_field(Value(i + 100), Value(i));
    }
    const Value long_key = vm.make_string("a long key that must be rooted during map growth");
    Value long_value = Value::null();
    {
        auto key_root = vm.gc.root(long_key);
        long_value = vm.make_string("a long value that must be rooted during map growth");
    }
    vm.gc.set_next_collection(0);
    object->set_field(long_key, long_value);
    vm.gc.collect();
    assert(!vm.gc.owns(first_storage));
    assert(object->find_field(long_key)->as_string_view() == long_value.as_string_view());
    for (int i = 0; i < 377; ++i) {
        assert(object->find_field(Value(i + 100))->as_int() == i);
    }
    for (int i = 0; i < 377; i += 2) {
        assert(object->erase_field(Value(i + 100)));
    }
    for (int i = 0; i < 377; ++i) {
        const Value* field = object->find_field(Value(i + 100));
        assert(i % 2 == 0 ? field == nullptr : field != nullptr && field->as_int() == i);
    }
    for (int i = 0; i < 128; ++i) {
        object->set_field(Value(i + 1000), Value(i + 1000));
    }
    std::size_t visited = 0;
    for (const auto& entry : object->fields) {
        assert(entry.state == 1);
        ++visited;
    }
    assert(visited == object->fields.size());

    PlainObject* other = vm.allocate<PlainObject>();
    auto other_root = vm.gc.root(other);
    object->set_field(Value::from_plain_object(other), Value(7));
    assert(object->find_field(Value::from_plain_object(other))->as_int() == 7);
    assert(object->find_field(Value::from_plain_object(object)) == nullptr);
    vm.gc.collect();
    assert(vm.gc.owns(other));

    PlainObject* tombstones = vm.allocate<PlainObject>();
    auto tombstones_root = vm.gc.root(tombstones);
    for (int i = 0; i < 5; ++i) {
        tombstones->set_field(Value(i), Value(i));
    }
    assert(tombstones->fields.storage()->capacity == 8);
    for (int i = 0; i < 5; ++i) {
        assert(tombstones->erase_field(Value(i)));
    }
    tombstones->set_field(Value(1000), Value(42));
    assert(tombstones->fields.storage()->capacity == 8);
    assert(tombstones->find_field(Value(1000))->as_int() == 42);

    PlainObject* aliases = vm.allocate<PlainObject>();
    auto aliases_root = vm.gc.root(aliases);
    for (int i = 0; i < 5; ++i) {
        aliases->set_field(Value(i), Value(i + 10));
    }
    const Value& existing_value = *aliases->find_field(Value(2));
    aliases->set_field(Value(100), existing_value); // Growth invalidates the source bucket.
    assert(aliases->find_field(Value(100))->as_int() == 12);
}

static void test_cached_result_values() {
    VM vm;
    ValueMap modules(vm.gc);
    vm.gc.set_next_collection(std::numeric_limits<std::size_t>::max());
    constexpr int module_count = 24;
    for (int index = 0; index < module_count; ++index) {
        const StringValue path = vm.make_string_value("a long module path number " + std::to_string(index));
        auto* results = vm.allocate_extra<SlotBufferObject<Value>>(0, 1);
        results->push_back(Value(index));
        if (index == 5) {
            auto old_buckets_root = vm.gc.root(modules.storage());
            vm.gc.set_next_collection(0);
            modules.set(path.as_value(), Value::from_gc_object(results)); // Force GC during map growth.
            vm.gc.set_next_collection(std::numeric_limits<std::size_t>::max());
        } else {
            modules.set(path.as_value(), Value::from_gc_object(results));
        }
    }
    const StringValue zero_path = vm.make_string_value("a long module path with no results");
    modules.set(zero_path.as_value(), Value::null());
    assert(modules.find(zero_path.view()) != nullptr);
    assert(modules.find(zero_path.as_value(), ValueHash{}(zero_path.as_value())) != nullptr);
    assert(modules.find(zero_path.view())->second.is_null());
    assert(modules.find("not imported") == nullptr);
    assert(modules.storage()->gc_size == sizeof(SlotBufferObject<ValueMapEntry>) +
               (modules.storage()->capacity - 1) * sizeof(ValueMapEntry));

    auto buckets_root = vm.gc.root(modules.storage());
    vm.gc.collect();
    for (int index = 0; index < module_count; ++index) {
        const std::string path = "a long module path number " + std::to_string(index);
        const ValueMapEntry* entry = modules.find(path);
        assert(entry != nullptr && entry->second.type == ValueType::GCObject);
        const auto* results = static_cast<SlotBufferObject<Value>*>(entry->second.as_object());
        assert(results->data()[0].as_int() == index);
        assert(vm.gc.owns(results));
        assert(vm.gc.owns(entry->first.as_object()));
    }
}

static void print_layout() {
    printf("sizeof(void*) = %zu, sizeof(size_t) = %zu, sizeof(CFunction) = %zu\n", sizeof(void*), sizeof(std::size_t),
        sizeof(CFunction));
    printf("sizeof(Value) = %zu, alignof(Value) = %zu, type offset = %zu\n", sizeof(Value), alignof(Value),
        offsetof(Value, type));
    printf("sizeof(Object) = %zu, sizeof(StringObject) = %zu\n", sizeof(Object), sizeof(StringObject));
    printf("sizeof(ClosureObject) = %zu, sizeof(UpvalueObject) = %zu\n", sizeof(ClosureObject), sizeof(UpvalueObject));
    printf("sizeof(FrameInfo) = %zu, sizeof(Stack) = %zu\n", sizeof(FrameInfo), sizeof(Stack));
    printf("sizeof(FieldObject) = %zu, sizeof(ClassObject) = %zu, sizeof(ObjectInstance) = %zu\n", sizeof(FieldObject),
        sizeof(ClassObject), sizeof(ObjectInstance));
    printf("sizeof(Thread) = %zu, sizeof(CompiledUnit) = %zu\n", sizeof(Thread), sizeof(CompiledUnit));
}

static void print_value(const Value& v) {
    printf("type=%-6s ", type_name(v.type));
    switch (v.type) {
        case ValueType::Null:
            printf("null\n");
            break;
        case ValueType::Bool:
            printf("%s\n", v.as_bool() ? "true" : "false");
            break;
        case ValueType::Int:
            printf("%lld\n", (long long)v.as_int());
            break;
        case ValueType::Float:
            printf("%f\n", v.as_float());
            break;
        case ValueType::Function:
            printf("function@%llu\n", (unsigned long long)v.function_entry());
            break;
        case ValueType::CFunction:
            printf("cfunction@0x%llx\n",
                static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(v.as_c_function())));
            break;
        case ValueType::ShortString:
        case ValueType::String:
            printf("\"%.*s\"\n", static_cast<int>(v.as_string_view().size()), v.as_string_view().data());
            break;
        case ValueType::Class:
            printf("class %s\n", v.as_class()->class_name.c_str());
            break;
        case ValueType::Object:
            printf("object of %s\n", v.as_instance()->class_value->class_name.c_str());
            break;
        case ValueType::PlainObject:
            printf("object\n");
            break;
        case ValueType::GCObject:
            printf("internal GC object\n");
            break;
    }
}

int main() {
    static_assert(std::is_base_of<FieldObject, ClassObject>::value);
    static_assert(std::is_base_of<FieldObject, ObjectInstance>::value);
    static_assert(std::is_base_of<FieldObject, PlainObject>::value);
    static_assert(!std::is_final<ClassObject>::value);

    test_value_type_flags();
    test_pointer_width_storage();
    test_gc_allocation_lifetime();
    test_gc_slot_buffers();
    test_gc_value_roots();
    test_value_map();
    test_cached_result_values();

    VM vm;
    // ---- 基本值；Function 指向 GC 管理的闭包对象 ----
    Value v_null = Value::null();
    Value v_bool = Value(true);
    Value v_int = Value((int64_t)42);
    Value v_flo = Value(3.14159);
    Value v_fun = make_test_function(vm);
    Value v_cfun = vm.make_c_function(noop_c_function, 1);
    Value v_empty = vm.make_string("");
    Value v_short = vm.make_string("12345678901234");
    Value v_long = vm.make_string("123456789012345");
    Value v_embedded_null = vm.make_string(std::string_view("a\0b", 3));

    print_value(v_null);
    print_value(v_bool);
    print_value(v_int);
    print_value(v_flo);
    print_value(v_fun);
    print_value(v_cfun);
    assert(v_fun.is_function());
    assert(v_fun.is_bytecode_function());
    assert(!v_fun.is_c_function());
    assert(v_fun.function_entry() == 0);
    assert(v_fun.as_closure()->is_bytecode());
    assert(v_cfun.is_function());
    assert(v_cfun.is_c_function());
    assert(!v_cfun.is_bytecode_function());
    assert(v_cfun.as_c_function() == noop_c_function);
    assert(v_cfun.as_closure()->is_c_function());
    assert(v_cfun.as_closure()->arity == 1);
    assert(v_empty.is_short_string());
    assert(v_empty.as_string_view().empty());
    assert(v_short.is_short_string());
    assert(v_short.as_string_view() == "12345678901234");
    assert(v_long.type == ValueType::String);
    assert(v_long.as_string_view() == "123456789012345");
    assert(v_embedded_null.type == ValueType::String);
    assert(v_embedded_null.as_string_view() == std::string_view("a\0b", 3));

    VM string_gc_vm;
    const std::size_t string_permanent_objects = string_gc_vm.gc.object_count();
    const std::size_t string_permanent_bytes = string_gc_vm.gc.allocated_bytes();
    constexpr std::string_view tail_string = "a long GC string";
    Value tail_value = string_gc_vm.make_string(tail_string);
    assert(tail_value.type == ValueType::String);
    assert(tail_value.as_string()->gc_size == sizeof(StringObject) + tail_string.size());
    assert(string_gc_vm.gc.allocated_bytes() == string_permanent_bytes + sizeof(StringObject) + tail_string.size());
    {
        auto tail_root = string_gc_vm.gc.root(tail_value);
        string_gc_vm.gc.collect();
        assert(string_gc_vm.gc.object_count() == string_permanent_objects + 1);
    }
    string_gc_vm.gc.collect();
    assert(string_gc_vm.gc.object_count() == string_permanent_objects);
    assert(string_gc_vm.gc.allocated_bytes() == string_permanent_bytes);

    // ---- GC 堆对象类型 ----
    Value v_str = vm.make_string("hello alang string");
    print_value(v_str);

    ClassObject* c = vm.allocate<ClassObject>("Player");
    Value v_class = Value::from_class(c);
    print_value(v_class);

    Value static_name = vm.make_string("player-class-long");
    c->set_field("name", static_name);
    assert(c->find_field("name") != nullptr);
    assert(c->find_field("name")->as_string_view() == "player-class-long");

    Value static_function = make_test_function(vm, 2);
    c->set_field("combine", static_function);
    assert(c->find_field("combine") != nullptr);
    assert(c->find_field("combine")->is_function());

    c->set_field("name", vm.make_string("Player"));
    assert(c->find_field("name")->as_string_view() == "Player");

    ClassObject* base_class = vm.allocate<ClassObject>("Base");
    ClassObject* child_class = vm.allocate<ClassObject>("Child");
    base_class->set_field("inherited", Value((int64_t)7));
    ClosureObject* base_method = make_test_function(vm, 1).as_closure();
    base_class->set_method("method", base_method);
    assert(child_class->set_base(base_class));
    assert(child_class->base == base_class);
    assert(child_class->inherits_from(base_class));
    assert(child_class->find_field("inherited")->as_int() == 7);
    assert(child_class->find_method("method") == base_method);
    Value class_member = Value::null();
    assert(child_class->find_class_member("method", class_member));
    assert(class_member.is_function());
    assert(class_member.as_closure() == base_method);

    base_class->set_field("shadowed", Value((int64_t)1));
    ClosureObject* child_method = make_test_function(vm, 1).as_closure();
    child_class->set_method("shadowed", child_method);
    assert(child_class->find_class_member("shadowed", class_member));
    assert(class_member.is_function());
    assert(class_member.as_closure() == child_method);
    child_class->set_field("shadowed", Value((int64_t)2));
    assert(child_class->find_class_member("shadowed", class_member));
    assert(class_member.is_int());
    assert(class_member.as_int() == 2);
    assert(!base_class->set_base(child_class));

    VM inheritance_gc_vm;
    const std::size_t inheritance_permanent_roots = inheritance_gc_vm.gc.object_count();
    ClassObject* collected_base = inheritance_gc_vm.allocate<ClassObject>("CollectedBase");
    ClassObject* rooted_child = inheritance_gc_vm.allocate<ClassObject>("RootedChild");
    assert(rooted_child->set_base(collected_base));
    {
        auto child_root = inheritance_gc_vm.gc.root(rooted_child);
        inheritance_gc_vm.gc.collect();
        assert(inheritance_gc_vm.gc.object_count() == inheritance_permanent_roots + 2);
    }
    inheritance_gc_vm.gc.collect();
    assert(inheritance_gc_vm.gc.object_count() == inheritance_permanent_roots);

    Value v_instance = Value::from_instance(vm.allocate<ObjectInstance>(c));
    v_instance.as_instance()->set_field("score", Value((int64_t)0));
    print_value(v_instance);
    assert(v_instance.as_instance()->find_field("score") != nullptr);

    PlainObject* plain_object = vm.allocate<PlainObject>();
    Value plain_value = Value::from_plain_object(plain_object);
    plain_object->set_field("score", Value((int64_t)42));
    assert(plain_value.is_plain_object());
    assert(plain_value.is_dynamic_object());
    assert(!plain_value.is_instance());
    assert(plain_object->find_field("score")->as_int() == 42);
    assert(vm.type_of(plain_value) == vm.object_class);
    assert(vm.is_instance_of(plain_value, vm.object_class));
    print_value(plain_value);

    plain_object->set_field(Value(static_cast<std::int64_t>(1)), vm.make_string("int"));
    plain_object->set_field(Value(1.0), vm.make_string("float"));
    plain_object->set_field(Value(true), vm.make_string("bool"));
    plain_object->set_field(v_instance, vm.make_string("object-key"));
    assert(plain_object->find_field(Value(static_cast<std::int64_t>(1)))->as_string_view() == "int");
    assert(plain_object->find_field(Value(1.0))->as_string_view() == "float");
    assert(plain_object->find_field(Value(true))->as_string_view() == "bool");
    assert(plain_object->find_field(v_instance)->as_string_view() == "object-key");
    assert(plain_object->fields.size() == 5);

    Value long_key = vm.make_string("123456789012345");
    plain_object->set_field(long_key, Value(static_cast<std::int64_t>(9)));
    assert(plain_object->find_field(vm.make_string("123456789012345"))->as_int() == 9);

    plain_object->frozen = true;
    assert(!plain_object->set_field("score", Value(static_cast<std::int64_t>(100))));
    assert(!plain_object->set_field("new", Value(static_cast<std::int64_t>(1))));
    assert(plain_object->find_field("score")->as_int() == 42);
    assert(plain_object->find_field("new") == nullptr);
    plain_object->frozen = false;
    assert(plain_object->set_field("score", Value(static_cast<std::int64_t>(100))));
    assert(plain_object->find_field("score")->as_int() == 100);

    ClassObject* cached_class = vm.allocate<ClassObject>("Cached");
    auto cached_class_root = vm.gc.root(cached_class);
    ObjectInstance* cached_instance = vm.allocate<ObjectInstance>(cached_class);
    auto cached_instance_root = vm.gc.root(cached_instance);
    Value cached_function = vm.make_c_function(noop_c_function);
    auto cached_function_root = vm.gc.root(cached_function);
    std::uint32_t all_metamethods = 0;
    for (std::uint8_t index = 0; index < static_cast<std::uint8_t>(MetaMethod::Count); ++index) {
        const MetaMethod method = static_cast<MetaMethod>(index);
        all_metamethods |= metamethod_mask(method);
        assert(cached_instance->find_metamethod(method) == nullptr);
    }
    assert(cached_instance->missing_metamethods == all_metamethods);
    assert(cached_class->missing_metamethods == all_metamethods);
    for (std::uint8_t index = 0; index < static_cast<std::uint8_t>(MetaMethod::Count); ++index) {
        const MetaMethod method = static_cast<MetaMethod>(index);
        cached_instance->set_field(vm.make_string_value(metamethod_name(method)), cached_function);
        assert((cached_instance->missing_metamethods & metamethod_mask(method)) == 0);
        assert(cached_instance->find_metamethod(method) == cached_instance->find_field(metamethod_name(method)));
    }

    ClassObject* cached_base = vm.allocate<ClassObject>("CachedBase");
    auto cached_base_root = vm.gc.root(cached_base);
    ClassObject* cached_child = vm.allocate<ClassObject>("CachedChild");
    auto cached_child_root = vm.gc.root(cached_child);
    assert(cached_child->set_base(cached_base));
    assert(cached_child->find_metamethod(MetaMethod::Get) == nullptr);
    assert((cached_child->missing_metamethods & metamethod_mask(MetaMethod::Get)) != 0);
    assert((cached_base->missing_metamethods & metamethod_mask(MetaMethod::Get)) != 0);
    cached_base->set_field(GET_METAMETHOD_NAME, cached_function);
    assert(cached_child->find_metamethod(MetaMethod::Get) == cached_base->find_field(GET_METAMETHOD_NAME));

    VM gc_vm;
    const std::size_t permanent_roots = gc_vm.gc.object_count();
    ClassObject* cycle_class = gc_vm.allocate<ClassObject>("Cycle");
    {
        auto class_root = gc_vm.gc.root(cycle_class);
        gc_vm.gc.set_next_collection(0);
        ObjectInstance* cycle_instance = gc_vm.allocate<ObjectInstance>(cycle_class);
        cycle_class->set_field("instance", Value::from_instance(cycle_instance));
        assert(gc_vm.gc.object_count() == permanent_roots + 3); // class, instance, field buckets
        gc_vm.gc.collect();
        assert(gc_vm.gc.object_count() == permanent_roots + 3);
    }
    gc_vm.gc.collect();
    assert(gc_vm.gc.object_count() == permanent_roots);

    VM plain_gc_vm;
    const std::size_t plain_permanent_roots = plain_gc_vm.gc.object_count();
    PlainObject* cyclic_plain = plain_gc_vm.allocate<PlainObject>();
    cyclic_plain->set_field("self", Value::from_plain_object(cyclic_plain));
    {
        auto plain_root = plain_gc_vm.gc.root(cyclic_plain);
        plain_gc_vm.gc.collect();
        assert(plain_gc_vm.gc.object_count() == plain_permanent_roots + 2);
    }
    plain_gc_vm.gc.collect();
    assert(plain_gc_vm.gc.object_count() == plain_permanent_roots);

    VM key_gc_vm;
    const std::size_t key_permanent_roots = key_gc_vm.gc.object_count();
    PlainObject* key_owner = key_gc_vm.allocate<PlainObject>();
    PlainObject* key_object = key_gc_vm.allocate<PlainObject>();
    key_owner->set_field(Value::from_plain_object(key_object), Value::null());
    {
        auto owner_root = key_gc_vm.gc.root(key_owner);
        key_gc_vm.gc.collect();
        assert(key_gc_vm.gc.object_count() == key_permanent_roots + 3);
    }
    key_gc_vm.gc.collect();
    assert(key_gc_vm.gc.object_count() == key_permanent_roots);

    printf("\ntrace GC cycle collection OK\n");
    print_layout();
    return 0;
}
