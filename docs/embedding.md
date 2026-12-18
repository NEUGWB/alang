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

## 调试与标准流重定向

完整的 CLI 命令、断点和单步语义、自定义 instruction hook 以及脚本 `debug` 接口参见[调试器使用指南](debugger.md)。

embed 程序可以在调用 closure 前把 `Debugger` 挂到当前 Thread。调试器和 Runtime 分别借用宿主提供的标准 C `FILE*`，都不会关闭它们，因此没有控制台的 GUI、服务或测试程序可以使用临时文件、管道或宿主自己的流：

```cpp
#include "alang/debug.h"
#include "alang/embed.h"

alang::Runtime runtime;
runtime.set_input(script_input);
runtime.set_output(script_output);
runtime.set_error_output(script_error);

alang::Handle chunk = runtime.compile("var value = 42\nprint(value)\n");
alang::Debugger debugger(debug_commands, debug_output);
debugger.attach(*runtime.vm().current_thread());
alang::CallResult result = runtime.call(chunk);
debugger.detach();
```

`debug_commands` 可以预先写入 `"n\np value\nc\n"`，也可以连接宿主 UI 的命令管道。调试输出与脚本的 `print` 输出相互独立。支持的运行控制命令是：`c` 继续，`n` 单步越过源码行，`si` 单步一条字节码，`s` 进入脚本函数，`f` 运行到当前函数返回。一个 `Debugger` 只挂接一个 Thread；脚本新建的 Thread 不自动继承调试 hook。重新调用 `attach` 会清空当前单步计划并再次在入口暂停，但保留已经设置的断点。

`Debugger` 还公开它自身使用的文本 I/O，因此宿主可以用同一个对象构造额外的交互逻辑：

```cpp
alang::Debugger debugger(debug_input, debug_output);
std::string command;
debugger.write("(alangdb) ");
if (debugger.read(command) == alang::Debugger::ReadResult::Line) {
    // 解析并执行 command
}
```

`Debugger::read` 从构造时传入的 input 读取任意长度的一行，去掉结尾 LF 及其前面的可选 CR，并以 `Line`、`End`、`Error` 区分成功、正常 EOF 和 I/O 错误；EOF 前最后一行没有换行符时仍先返回 `Line`。`Debugger::write` 向构造时传入的 output 原样写入，不自动追加换行，并在成功后 flush，适合立即显示提示符。两者都只借用 `FILE*`，不关闭流。内置命令循环本身也调用这两个公开方法，因此 `alang.exe -d` 的输入输出和命令行为不变。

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
