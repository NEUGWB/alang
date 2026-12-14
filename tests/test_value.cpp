#include "alang/vm.h"
#include <cstdio>

using namespace alang;

static int noop_c_function(VM&) { return 0; }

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
            printf("function@%llu\n", (unsigned long long)v.as_function());
            break;
        case ValueType::CFunction:
            printf("cfunction@0x%llx\n",
                static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(v.as_c_function())));
            break;
        case ValueType::ShortString:
        case ValueType::String:
            printf("\"%.*s\"\n", static_cast<int>(v.as_string_view().size()), v.as_string_view().data());
            break;
        case ValueType::Bytes:
            printf("[%zu bytes]\n", v.as_bytes()->data.size());
            break;
        case ValueType::Class:
            printf("class %s\n", v.as_class()->class_name.c_str());
            break;
        case ValueType::Object:
            printf("object of %s\n", v.as_instance()->class_value->class_name.c_str());
            break;
    }
}

int main() {
    VM vm;
    // ---- 基本值；Function 指向 GC 管理的闭包对象 ----
    Value v_null = Value::null();
    Value v_bool = Value(true);
    Value v_int = Value((int64_t)42);
    Value v_flo = Value(3.14159);
    Value v_fun = vm.make_function(123);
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
    assert(v_fun.as_function() == 123);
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
    assert(string_gc_vm.gc.allocated_bytes() ==
        string_permanent_bytes + sizeof(StringObject) + tail_string.size());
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

    BytesObject* b = vm.allocate<BytesObject>();
    b->data = {0x01, 0x02, 0x03, 0x04};
    Value v_bytes = Value::from_bytes(b);
    print_value(v_bytes);

    ClassObject* c = vm.allocate<ClassObject>("Player");
    Value v_class = Value::from_class(c);
    print_value(v_class);

    Value static_name = vm.make_string("player-class-long");
    c->set_field("name", static_name);
    assert(c->find_field("name") != nullptr);
    assert(c->find_field("name")->as_string_view() == "player-class-long");

    Value static_function = vm.make_function(456, 2);
    c->set_field("combine", static_function);
    assert(c->find_field("combine") != nullptr);
    assert(c->find_field("combine")->is_function());

    c->set_field("name", vm.make_string("Player"));
    assert(c->find_field("name")->as_string_view() == "Player");

    ClassObject* base_class = vm.allocate<ClassObject>("Base");
    ClassObject* child_class = vm.allocate<ClassObject>("Child");
    base_class->set_field("inherited", Value((int64_t)7));
    ClosureObject* base_method =
        vm.allocate_extra<ClosureObject>(0, std::uint64_t{123}, 1, false, std::size_t{0});
    base_class->add_method("method", base_method);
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
    ClosureObject* child_method =
        vm.allocate_extra<ClosureObject>(0, std::uint64_t{456}, 1, false, std::size_t{0});
    child_class->add_method("shadowed", child_method);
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

    VM gc_vm;
    const std::size_t permanent_roots = gc_vm.gc.object_count();
    ClassObject* cycle_class = gc_vm.allocate<ClassObject>("Cycle");
    {
        auto class_root = gc_vm.gc.root(cycle_class);
        gc_vm.gc.set_next_collection(0);
        ObjectInstance* cycle_instance = gc_vm.allocate<ObjectInstance>(cycle_class);
        cycle_class->set_field("instance", Value::from_instance(cycle_instance));
        assert(gc_vm.gc.object_count() == permanent_roots + 2);
        gc_vm.gc.collect();
        assert(gc_vm.gc.object_count() == permanent_roots + 2);
    }
    gc_vm.gc.collect();
    assert(gc_vm.gc.object_count() == permanent_roots);

    printf("\ntrace GC cycle collection OK\n");
    printf("sizeof(Value) = %zu bytes\n", sizeof(Value));
    return 0;
}
