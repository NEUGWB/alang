# 在 C++ 中嵌入 alang

面向宿主程序的入口位于 `alang/embed.h`。通常只需要创建一个 `alang::Runtime`，不必直接管理 VM 栈或 GC 根。

## 编译和调用脚本函数

```cpp
#include "alang/embed.h"

alang::Runtime runtime;
alang::Handle chunk = runtime.compile(R"(
    fun add(left, right) {
        return left + right
    }
    return add
)");

alang::CallResult loaded = runtime.call(chunk);
alang::Handle add = loaded.values[0];
alang::CallResult result = runtime.call(add, {runtime.integer(20), runtime.integer(22)});
std::int64_t answer = result.values[0].as_int();
```

`compile` 只生成 chunk closure，不会自动执行。`call` 保留脚本实际返回的全部值；失败时 `succeeded` 为 `false`，错误字符串位于 `error` Handle，也可用 `error_message()` 临时查看。

## global、Class 和 Object

global 必须在编译引用它的脚本之前注册，因为编译器会验证未解析名字：

```cpp
runtime.set_global("host_value", runtime.integer(42));
alang::Handle value = runtime.global("host_value");
```

脚本返回的 Class 可以直接实例化和交互：

```cpp
alang::Handle object = runtime.new_instance(script_class);
runtime.set_member(object, "name", runtime.string("demo"));
alang::Handle name = runtime.member(object, "name");
alang::CallResult result = runtime.call_method(object, "run", {runtime.integer(1)});
```

宿主也可以创建脚本可见的 Class、指定单一基类，并把脚本 closure 或 CFunction 加入 method 表：

```cpp
alang::Handle base = runtime.create_class("Base");
runtime.add_method(base, "run", script_function);
alang::Handle child = runtime.create_class("Child", base);
alang::Handle object = runtime.new_instance(child);
```

method 调用遵循语言自身规则：receiver 作为第一个参数传入。Class field 中的函数属于静态成员，不自动传入 Class；普通 Object 函数字段也不传 receiver，只有它遮蔽同名 method 时才继续采用 method 调用约定。

## Handle 和 GC

`Handle` 是持久 GC 根，可以复制。只要任意 Handle 存活，对应的字符串、closure、CompiledUnit、Class 或 Object 就不会被回收。不要把 `Handle::value()` 返回的引用保存到 Handle 生命周期之外。

运行时持久文本统一使用 `StringValue`：短字符串仍内联在 16 字节 `Value` 中，长字符串由 GC 管理。global/field/method key、Class 名、字节码名称池和 Thread 错误都会参与追踪。解析器 AST、文件路径、C++ 异常等宿主临时文本仍使用标准库字符串，它们不属于脚本堆，也不应依赖某个 VM 的 GC 生命周期。

高级原生扩展可通过 `runtime.vm()` 使用底层 CFunction ABI；固定参数、变参和多返回值规则见 [CFunction 扩展指南](cfunction-extension.md)。
