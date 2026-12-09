#include "value.h"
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
    // ---- 基本值；Function 内部持有引用计数闭包对象 ----
    Value v_null = Value::null();
    Value v_bool = Value(true);
    Value v_int = Value((int64_t)42);
    Value v_flo = Value(3.14159);
    Value v_fun = Value::from_function(123);
    Value v_cfun = Value::from_c_function(noop_c_function, 1);
    Value v_empty = Value::from_string("");
    Value v_short = Value::from_string("12345678901234");
    Value v_long = Value::from_string("123456789012345");
    Value v_embedded_null = Value::from_string(std::string_view("a\0b", 3));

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

    // ---- 堆对象类型（需要引用计数） ----
    StringObject* s = new StringObject("hello alang");
    Value v_str = Value::from_string(s);
    print_value(v_str);

    BytesObject* b = new BytesObject();
    b->data = {0x01, 0x02, 0x03, 0x04};
    Value v_bytes = Value::from_bytes(b);
    print_value(v_bytes);

    ClassObject* c = new ClassObject("Player");
    Value v_class = Value::from_class(c);
    print_value(v_class);

    Value static_name = Value::from_string("player-class-long");
    StringObject* static_name_object = static_name.as_string();
    c->set_field("name", static_name);
    assert(static_name_object->refcount == 2);
    static_name.release();
    assert(static_name_object->refcount == 1);
    assert(c->find_field("name") != nullptr);
    assert(c->find_field("name")->as_string_view() == "player-class-long");

    Value static_function = Value::from_function(456, 2);
    ClosureObject* static_closure = static_function.as_closure();
    c->set_field("combine", static_function);
    assert(static_closure->refcount == 2);
    static_function.release();
    assert(static_closure->refcount == 1);
    assert(c->find_field("combine") != nullptr);
    assert(c->find_field("combine")->is_function());

    c->set_field("name", Value::from_string("Player"));
    assert(c->find_field("name")->as_string_view() == "Player");

    Value v_instance = Value::from_instance(new ObjectInstance(c));
    v_instance.as_instance()->set_field("score", Value((int64_t)0));
    print_value(v_instance);
    assert(v_instance.as_instance()->find_field("score") != nullptr);

    // ---- 引用计数验证 ----
    printf("\n--- refcount test ---\n");
    printf("string refcount before copy = %d\n", s->refcount);
    Value v_str2 = v_str.retain_copy();
    printf("string refcount after copy  = %d\n", s->refcount);
    v_str2.release();
    printf("string refcount after release = %d\n", s->refcount);

    // ---- 释放所有堆对象 ----
    v_str.release();
    v_bytes.release();
    v_class.release();
    v_instance.release();
    v_fun.release();
    v_cfun.release();
    v_empty.release();
    v_short.release();
    v_long.release();
    v_embedded_null.release();

    printf("\nall values released OK\n");
    printf("sizeof(Value) = %zu bytes\n", sizeof(Value));
    return 0;
}
