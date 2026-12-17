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

`compile` 只生成 chunk closure，不会自动执行。`call` 保留脚本实际返回的全部值；失败时 `succeeded` 为 `false`，`error` Handle 持有 GC 管理的 Error Object。`error_message()` 只返回原始消息，`error_trace()` 返回包含源码位置和调用栈的格式化文本，`Handle::is_error()` 可判断 Handle 是否为 Error。Error 内部还保存结构化 frames，使用底层 API 的宿主可以将 Handle 转成 `ErrorObject` 后逐帧读取。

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

method 调用遵循语言自身规则：receiver 作为第一个参数传入。Class field 中的函数属于静态成员，不自动传入 Class；普通 Object 函数字段也不传 receiver，只有它遮蔽同名 method 时才继续采用 method 调用约定。每个 `create_class` 结果都带有静态函数字段 `inherits`，脚本可用 `Child.inherits(Base)` 查询单继承链。

不需要 Class 和 method 表时，可以创建只有动态 fields 的对象：

```cpp
alang::Handle record = runtime.create_object();
runtime.set_member(record, "name", runtime.string("demo"));
alang::Handle name = runtime.member(record, "name");
```

对应的脚本入口是 `object.create()`。这种对象不属于脚本 Class，函数字段始终作为普通 callback 调用，不自动注入 receiver；若需要接收对象本身，可以显式定义 `__call`、`__get`、`__set` 等元方法。`Handle::is_object()` 对 Class 实例和纯字段对象都返回 `true`，两者可分别由 `ValueType::Object` 和 `ValueType::PlainObject` 区分。

脚本调用 `freeze(object)` 后，`Runtime::set_member` 对该对象返回 `false`，不会覆盖或新增字段；对于冻结的 Class，`Runtime::add_method` 同样返回 `false`。调用 `unfreeze(object)` 后恢复写入。两个 global 都返回原对象，可以通过普通 `Runtime::call` 从宿主侧调用。冻结只约束当前 `FieldObject` 的动态 fields，不递归处理字段引用的其他对象。VM 内建 Class 和运行时创建的 Error Object 默认已经冻结；宿主若确实需要修改，可先调用脚本 global `unfreeze`。

## Handle 和 GC

`Handle` 是持久 GC 根，可以复制。只要任意 Handle 存活，对应的字符串、closure、CompiledUnit、Class 或 Object 就不会被回收。不要把 `Handle::value()` 返回的引用保存到 Handle 生命周期之外。

运行时持久文本统一使用 `StringValue`：短字符串仍内联在 16 字节 `Value` 中，长字符串由 GC 管理。global/field/method key、Class 名、字节码名称池和 Error Object 的消息、栈帧名称都会参与追踪。解析器 AST、文件路径、C++ 异常等宿主临时文本仍使用标准库字符串，它们不属于脚本堆，也不应依赖某个 VM 的 GC 生命周期。

高级原生扩展可通过 `runtime.vm()` 使用底层 CFunction ABI；创建脚本可见的原生 Class 时应调用 `VM::make_class`，不要直接 `allocate<ClassObject>`，这样 Class 会自动取得标准的 `inherits` 静态字段。固定参数、变参和多返回值规则见 [CFunction 扩展指南](cfunction-extension.md)。

基础值和 Object 都通过各自的 `ClassObject` 分派 method。原生扩展可用 `ClassObject::add_method` 注册自动接收 receiver 的方法；需要计算值的无参操作也注册成 method，并在脚本中写成 `value.name()`。Class 自身的静态成员仍使用 `set_field`，与实例 method 相互独立。
