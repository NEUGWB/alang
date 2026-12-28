# 在 C++ 中嵌入 alang

面向宿主程序的入口位于 `alang/embed.h`。宿主创建 `VM`，再用 `Runtime(VM&)` 借用它；日常调用不必直接管理 VM 栈或 GC 根。创建 VM 的源文件需显式包含 `alang/vm.h`，`embed.h` 不再间接包含它。

## 编译和调用脚本函数

```cpp
#include "alang/embed.h"
#include "alang/vm.h"

alang::VM machine;
alang::Runtime runtime(machine);
alang::Value chunk = runtime.compile(R"(
    fun add(left, right) {
        return left + right
    }
    return add
)");

alang::CallResult loaded = runtime.call(chunk);
alang::Value add = loaded.values()[0];
alang::CallResult result = runtime.call(add, {runtime.integer(20), runtime.integer(22)});
std::int64_t answer = result.values()[0].as_int();
```

`compile` 只生成 chunk closure，不会自动执行。第二个参数可指定诊断和调用栈中的源码名；省略时 VM 自动生成 `<dostring:N>`。`loadfile` 从文件编译并返回 chunk closure，同样不会执行：

```cpp
alang::Value named = runtime.compile(source, "<generated-config>");
alang::Value file = runtime.loadfile("scripts/main.al");
```

嵌入模式默认只在内存中生成字节码，不会写出 `.alc` 文件。若不需要行号、局部变量表等调试信息，可将最后一个参数设为 `false`：

```cpp
alang::Value chunk = runtime.compile("return 40 + 2", "<host-code>", false);
alang::CallResult result = runtime.call(chunk);
// result.values()[0].as_int() == 42

alang::Value file = runtime.loadfile("scripts/main.al", false);
```

`VM::loadstring(code, name, false)` 和 `VM::loadfile(path, false)` 也支持相同选项，但返回的是当前 Thread 上的栈槽。省略参数时仍生成调试信息。这里的“无调试信息”不是跳过字节码编译：VM 只能运行字节码，目前没有直接解释 AST 的执行路径。对已有 `.alc` 使用 `loadfile(path, false)` 不会剥离文件中的调试信息。细节见[字节码文件与加载](bytecode-file.md)。

## 手写字节码：低层嵌入入口

确实需要自行生成指令时，可以直接构造 `CompiledUnitBuilder`，打包为 GC 管理的 `CompiledUnit`，再创建并调用 chunk closure。下面的单元不经过 Parser/Compiler，也不写 `.alc` 文件：

```cpp
#include "alang/bytecode.h"
#include "alang/compiled_unit.h"
#include "alang/embed.h"
#include "alang/vm.h"

alang::VM machine;
alang::Runtime runtime(machine);
alang::CompiledUnitBuilder builder;
auto& chunk_proto = builder.function_prototypes.front(); // 索引 0 是顶层 chunk
chunk_proto.stack_size = 1;                              // 本例只使用 r0
chunk_proto.code = {
    alang::iLoadInt(0, 42),
    alang::iReturnValue(0),
};

alang::CompiledUnit* unit = machine.pack_compiled_unit(builder);
auto unit_root = machine.gc.root(unit); // make_function 可能触发 GC
alang::Value chunk = runtime.root_value(machine.make_function(unit, 0));
alang::CallResult result = runtime.call(chunk);
// result && result.values().size() == 1 && result.values()[0].as_int() == 42
```

也可以完全不使用 `Runtime`，在上例的 `unit_root` 仍存活时直接走 VM 栈。用下面的代码替换上例创建 `chunk` 和调用它的两行：

```cpp
alang::Thread& thread = *machine.current_thread();
const int base = thread.stack.size();
thread.stack.push(machine.make_function(unit, 0));
if (machine.call(base, 0)) {
    const int result_count = thread.stack.size() - base;
    // 本例 result_count == 1，返回值位于 thread.stack.at(base)。
    thread.stack.truncate(base);
} else {
    const auto trace = thread.error.trace_text();
    // 将 trace 交给宿主的日志或错误处理逻辑。
    thread.stack.truncate(base);
    thread.clear_error(); // 若准备继续使用此 Thread
}
```

`VM::call(function_slot, nargs)` 要求函数在指定栈槽，紧随其后是 `nargs` 个实参；成功时该区域由实际返回值替换，可能是零个、一个或多个。它不会替宿主永久保活取出的返回值；若要在清理栈后继续持有 GC 值，先用 `runtime.root_value(value)` 或把值放进宿主自己维护的根。失败时可从当前 Thread 的 `error` 取得诊断；清理栈和清除错误由宿主负责。

`FunctionPrototype` 保存指令、常量、形参数、变参标志、所需寄存器数，以及可选的调试信息。`function_prototypes[0]` 是入口；其他原型可由 `iMakeClosure` 引用。普通对象或类不必通过 Builder 创建，直接使用 `Runtime::create_class` 等宿主接口。若确实需要保存手写单元，顶层 closure 可传给 `runtime.save_bytecode_file(chunk, path)`；文件格式不接受指针值常量，也不保存已捕获的闭包实例。

此接口面向可信的字节码生成器，而不是安全的任意字节码输入：`pack_compiled_unit` **不校验**指令或寄存器布局，编码工厂会按字段位宽掩码截断超范围参数；错误的指令可能读取未初始化寄存器或越界。须自行保证每个可达路径都正确返回、`stack_size` 覆盖使用的寄存器、原型/常量/跳转索引有效、闭包捕获描述符正确。`.alc` 加载器虽有布局校验，也不做完整的数据流证明。

GC 保活分两段：Builder 不是 GC 对象，`pack_compiled_unit` 仅在**打包期间**临时追踪它；若构造 Builder 时放入 GC 管理的长字符串或对象，并在构造完成前继续进行可能触发 GC 的分配，宿主须先用 `machine.gc.root(value)` 保活它们。打包返回后，创建 closure 前须像示例那样保护 `unit`；长期保留返回的 `Value` 则用 `runtime.root_value`，不再使用时可调用 `runtime.release(chunk)`。若要让手写字节码成为稳定的公共嵌入接口，后续适合补 Builder 构造期的 RAII 根和公开的验证/打包入口；目前只建议在受控场景使用。

## 脚本模块、调用结果与错误处理

脚本的 `import('name.al')` 先查调用脚本所在目录，再按添加顺序查宿主目录，最后查可执行文件旁的 `modules`。不隐式查进程 cwd。它原样返回 chunk 的零个或多个值，按规范化文件路径缓存整组结果；没有返回值的模块也只执行一次。宿主可以在运行脚本前配置同一个 VM：

```cpp
machine.add_import_directory("scripts/shared");
machine.add_import_directory("plugins");
machine.set_standard_module_directory("path/to/standard/modules"); // 可选；空路径可关闭
```

这些目录在配置时转为绝对路径；`machine.clear_import_directories()` 清空宿主添加的目录，不影响标准目录。绝对 import 路径和 `./`、`../` 相对路径只查指定位置。完整规则见[模块设计](module-design.md)。

`call` 保留脚本实际返回的全部值，通过只读的 `values()` 访问；失败时 `succeeded()` 为 `false`，`error()` 返回持有 GC 管理 Error Object 的 `const Value&`，没有错误时为 `Value::null()`。也可以用 `if (!result)` 判断调用失败。`error_message()` 只返回原始消息，`error_trace()` 返回包含源码位置和调用栈的格式化文本，`Runtime::is_error(value)` 可判断值是否为 Error。成功返回一个 Error Value 不等于调用失败。宿主也可用 `make_error(message)` 创建尚未抛出的 Error Value。Error 内部还保存结构化 frames，使用底层 API 的宿主可以把 Value 转成 `ErrorObject` 后逐帧读取。

CFunction 抛出的 C++ 异常会继续传播给宿主，不自动转换成脚本 Error。调用边界会先展开此次调用创建的帧、关闭仍指向这些帧的 upvalue，并恢复栈与变参状态；宿主捕获异常后可以继续使用同一 VM。这个规则也覆盖 `get_member`、`set_member`、运算及迭代器准备过程中执行的脚本元方法。

## Array 和 Object 便利接口

### 接口命名迁移

这些旧名称已替换，不保留别名；仓库内调用和脚本示例已同步更新：

| 旧名称 | 当前名称 | 原因 |
| --- | --- | --- |
| `Value::is_object()` | `is_gc_object()` | 判断 GC 堆值，包含长字符串、函数、Class，不只是脚本实例 |
| `Value::as_function()` | `function_entry()` | 返回字节码入口地址，取函数对象仍用 `as_closure()` |
| `Runtime::call_method()` | `call_member()` | 也可调用普通 callback 字段或 `__get` 返回的 callable |
| `Runtime/ClassObject::add_method()` | `set_method()` | 可覆盖已有方法，不限于新增 |
| `array.tostring()` | `array.to_string()` | 与 bytes.to_string、string.to_number 命名一致 |

### 容器与字段操作

核心不依赖具体标准库。Array/Bytes 的 C++ 工厂位于各自头文件，使用前仍需注册：

```cpp
#include "alang/embed.h"
#include "alang/vm.h"
#include "stdlib/array.h"
#include "stdlib/bytes.h"

alang::VM machine;
alang::Runtime runtime(machine);
alang::register_array(machine);
alang::register_bytes(machine);

// 低层工厂不永久保活返回值；交给 Runtime 或 gc.root 才能跨后续 GC 使用。
alang::Value values = runtime.root_value(alang::make_array(machine));
alang::as_array(values)->push(runtime.integer(10));
runtime.set_member(values, runtime.integer(0), runtime.integer(42));
alang::CallResult item = runtime.get_member(values, runtime.integer(0));

alang::Value data = runtime.root_value(alang::make_bytes(machine, 8));
alang::as_bytes(data)->data[0] = 255;
```

`as_array/as_bytes` 做原生动态类型检查，不匹配返回 `nullptr`；`make_array/make_bytes` 未注册时抛出 `std::logic_error`。Bytes 可指定第三个参数 `ByteOrder::Big/Little`，默认本机端序。`ArrayObject::at/set` 检查下标，越界抛出 `std::out_of_range`；`push` 追加，`resize` 扩大时填充 null。C++ 直接操作原生存储不触发元方法。

脚本 `a[index]` 和 C++ `get_member/set_member(a, Value(index), ...)` 使用相同规则：Int key 访问从 0 开始的 Array 元素，必须已在范围内；非整数 key 仍是动态字段。`assign(a, Value(0), value)` 或脚本 `object.raw_set` 是原始字段写入，会遮蔽下标元方法；不是数组元素写入。

Object 自身字段接口如下，均接受任意 Value key；查询和删除还提供字符串名重载：

| Runtime 接口 | 行为 |
| --- | --- |
| `own_field(object, key)` | 返回 `optional<Value>`，不存在为 `nullopt`，存在且为 null 仍有值 |
| `has_field(object, key)` | 只检查自身 fields，不含继承字段、methods 或元方法结果 |
| `assign(object, key, value)` | 原始写入自身字段，不触发 `__set`，冻结时返回 false |
| `erase_field(object, key)` | 删除自身字段；不存在、冻结或参数不是字段对象时返回 false |
| `field_keys(object)` | 返回产出 key 的快照迭代函数 |
| `field_items(object)` | 返回产出 key、value 两个值的快照迭代函数 |

`member` 保持原有规则：不触发元方法，但对 Class 会查继承链；严格限定自身字段时用 `own_field`。快照迭代无顺序保证，包含值为 null 的字段，创建后修改/删除原对象的字段不会影响快照；只有返回零个值表示结束。返回的迭代函数可以用 `call` 连续调用，也可交给 `prepare_iterator/iterator_next`。底层同等入口在 `alang/object.h`：`field_keys(vm, object)`、`field_items(vm, object)`；它们不会永久保活返回值。迭代要求字段对象，非法类型抛出 `std::invalid_argument`。

## 调试与标准流重定向

完整的 CLI 命令、断点和单步语义、自定义 instruction hook 以及脚本 `debug` 接口参见[调试器使用指南](debugger.md)。

embed 程序可以在调用 closure 前把 `Debugger` 挂到当前 Thread。调试器和 Runtime 分别借用宿主提供的标准 C `FILE*`，都不会关闭它们，因此没有控制台的 GUI、服务或测试程序可以使用临时文件、管道或宿主自己的流：

```cpp
#include "alang/debug.h"
#include "alang/embed.h"
#include "alang/vm.h"

alang::VM machine;
alang::Runtime runtime(machine);
runtime.set_input(script_input);
runtime.set_output(script_output);
runtime.set_error_output(script_error);

alang::Value chunk = runtime.compile("var value = 42\nprint(value)\n");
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
std::optional<alang::Value> value = runtime.global("host_value");
```

脚本返回的 Class 可以直接实例化和交互：

```cpp
alang::Value object = runtime.new_instance(script_class);
runtime.assign(object, "name", runtime.string("demo"));
std::optional<alang::Value> name = runtime.member(object, "name");
alang::CallResult result = runtime.call_member(object, "run", {runtime.integer(1)});
```

宿主也可以创建脚本可见的 Class、指定单一基类，并把脚本 closure 或 CFunction 加入 method 表：

```cpp
alang::Value base = runtime.create_class("Base");
runtime.set_method(base, "run", script_function);
alang::Value child = runtime.create_class("Child", base);
alang::Value object = runtime.new_instance(child);
```

method 调用遵循语言自身规则：receiver 作为第一个参数传入。Class field 中的函数属于静态成员，不自动传入 Class；普通 Object 函数字段也不传 receiver，只有它遮蔽同名 method 时才继续采用 method 调用约定。每个 `create_class` 结果都带有静态函数字段 `inherits`，脚本可用 `Child.inherits(Base)` 查询单继承链。

不需要 Class 和 method 表时，可以创建只有动态 fields 的对象：

```cpp
alang::Value record = runtime.create_object();
runtime.assign(record, "name", runtime.string("demo"));
std::optional<alang::Value> name = runtime.member(record, "name");
```

对应的脚本入口是 `object.create()`。这种对象不属于脚本 Class，函数字段始终作为普通 callback 调用，不自动注入 receiver；若需要接收对象本身，可以显式定义 `__call`、`__get`、`__set` 等元方法。`Value::is_dynamic_object()` 对 Class 实例和纯字段对象都返回 `true`，两者可分别由 `ValueType::Object` 和 `ValueType::PlainObject` 区分。

脚本调用 `freeze(object)` 后，`Runtime::assign` 对该对象返回 `false`，不会覆盖或新增字段；对于冻结的 Class，`Runtime::set_method` 同样返回 `false`。调用 `unfreeze(object)` 后恢复写入。两个 global 都返回原对象，可以通过普通 `Runtime::call` 从宿主侧调用。冻结只约束当前 `FieldObject` 的动态 fields，不递归处理字段引用的其他对象。VM 内建 Class 和运行时创建的 Error Object 默认已经冻结；宿主若确实需要修改，可先调用脚本 global `unfreeze`。

## Value 和 GC

嵌入 API 直接收发 16 字节的 `Value`，没有 per-Value 持有包装、shared_ptr 或引用计数。VM 由宿主创建并拥有，`Runtime(VM&)` 只借用它，而且不可复制、不可移动。VM 必须比 Runtime、所有 CallResult 及仍在使用的 Value 活得更久；通常先声明 VM，再声明 Runtime。CallResult 不依赖 Runtime 包装器的存活。

`CallResult` 自己保存返回值和一个 Error Value；无错误时 Error Value 为 `null`。构造时统计其中的 GC 对象，再将其指针放入独立 `CallResultObject` 的尾随数组。GC 只遍历这些指针，不再逐次判断 Value 类型。纯 Int、Float、Bool、Null、内联短字符串或零返回值不分配结果 GC 对象。结果对象分配前会通过 `RootGuard` 直接保护原有的 Value 数组及 Error Value，避免分配触发 GC 时提前回收。详细布局与计量边界见[内存与 GC 分配方式](memory-management.md)。

每个 CallResult 拥有独立的结果根，析构时自动摘根并释放 `CallResultObject`，无须逐值 `release`。结果可移动构造，但不可复制或赋值，支持任意销毁顺序；多个结果引用同一个对象时互不影响。`values()`、`error()` 是只读访问器，不能替换其中的值，以免与指针数组脱节；值所引用的脚本对象仍按原有规则读写。

复制裸 Value 不会保活对象。如果需要在 CallResult 析构后继续保存其中的 closure、Class、Object 或长字符串，应趁结果仍存活时调用 `root_value`，或写入其他可达对象/global：

```cpp
alang::Value saved;
{
    alang::CallResult result = runtime.call(chunk);
    saved = runtime.root_value(result.values().at(0));
}
runtime.collect_garbage(); // saved 仍由宿主持久根保护
// 使用 saved 后：
runtime.release(saved);
```

不要把 `runtime.call(chunk).values()[0]` 仅复制给裸 Value 就长期保存；临时结果在该语句末尾析构。可以先保存 CallResult，也可以在同一表达式中调用 `runtime.root_value(runtime.call(chunk).values().at(0))`。

直接返回 Value 或 optional<Value> 的接口（如 `compile`、`loadfile`、`create_object`、`member`）仍自动加入 VM 的宿主持久根集合。`release(value)` 按对象身份解除持久根，`release_all()` 解除全部持久根；两者都不移除存活 CallResult 的独立结果根。持久根按对象身份去重，不代表多个组件各自的所有权。移除根后，只有其他可达引用仍在时对象才会继续存活；不得继续使用可能已回收的裸 Value。销毁 Runtime 不会销毁 VM，也不会隐式清空持久根。

旧宿主代码需把 `.values`、`.error`、`.succeeded` 改成相应访问器，并删除仅为临时调用结果而写的逐值 release。更详细的实现和迁移约束见[近期实施计划](post-migration-plan.md#1-callresult-的-gc-结果对象)。

宿主通过底层 VM 分配自定义 `Object` 子类后，可用 `root_value` 安全地交给高层接口：

```cpp
struct NativeObject final : alang::ObjectInstance {
    explicit NativeObject(alang::ClassObject* type) : ObjectInstance(type) {}
};

alang::Value type = runtime.create_class("NativeObject");
auto* object = runtime.vm().allocate<NativeObject>(type.as_class());
alang::Value value = runtime.root_value(alang::Value::from_instance(object));
```

`root_value` 用于把底层 VM API 或 CallResult 产生的 Value 加入同一个宿主持久根集合。它接受基础值和当前 VM 的 GC 对象；传入其他 VM 所拥有的对象会抛出 `std::invalid_argument`，避免 GC 根挂到错误的堆上。

运行时持久文本统一使用 `StringValue`：短字符串仍内联在 16 字节 `Value` 中，长字符串由 GC 管理。global/field/method key、Class 名、字节码名称池和 Error Object 的消息、栈帧名称都会参与追踪。解析器 AST、文件路径、C++ 异常等宿主临时文本仍使用标准库字符串，它们不属于脚本堆，也不应依赖某个 VM 的 GC 生命周期。

高级原生扩展可通过 `runtime.vm()` 使用底层 CFunction ABI；创建脚本可见的原生 Class 时应调用 `VM::make_class`，不要直接 `allocate<ClassObject>`，这样 Class 会自动取得标准的 `inherits` 静态字段。固定参数、变参和多返回值规则见 [CFunction 扩展指南](cfunction-extension.md)。

基础值和 Object 都通过各自的 `ClassObject` 分派 method。原生扩展可用 `ClassObject::set_method` 注册自动接收 receiver 的方法；需要计算值的无参操作也注册成 method，并在脚本中写成 `value.name()`。Class 自身的静态成员仍使用 `set_field`，与实例 method 相互独立。

需要给 CFunction 绑定宿主值时，可传入 capture 列表。值被复制到 closure 的 closed upvalues 中，并由 GC 跟踪；CFunction 通过 `current_closure()` 和 `read_upvalue()` 读取：

```cpp
alang::Value function = runtime.c_function(native_function, 1, {runtime.integer(42)});
```

## 类型、字段和运算

`type_of(value)` 返回实际负责该值成员分派的 Class Value；`is_instance_of(value, type)` 同时支持精确类型和单继承链判断。`freeze`、`unfreeze` 直接设置 Class、Class 实例或 PlainObject 的可写状态并报告是否成功。

除字符串名称版本外，`member` 和 `assign` 也接受任意 `Value` 作为 key，因此可以直接操作以 `42` 等值为 key 的字段：

```cpp
alang::Value key = runtime.integer(42);
runtime.assign(object, key, runtime.string("answer"));
std::optional<alang::Value> value = runtime.member(object, key);
```

这两个 API 刻意提供“直接字段”语义：它们不执行 `__get`/`__set`；`member` 在不存在时返回 `std::nullopt`，`assign` 则直接新增字段。字符串 key 查询 Class 时仍遵守现有 Class 静态成员和 method 查找规则。

需要与脚本 `object[key]` 和 `object[key] = value` 相同的分派语义时，使用 `get_member` 和 `set_member`。它们先处理已有 field 或 method，再按语言规则触发 `__get`/`__set`；未冻结对象的缺失字段读取返回 `null`，冻结对象则报错。由于元方法可能执行脚本并失败，结果使用 `CallResult`：

```cpp
alang::CallResult read = runtime.get_member(object, key);
alang::CallResult written = runtime.set_member(object, key, runtime.integer(42));
```

读取成功时 `read.values()` 恰有一个值；赋值成功时 `written.values()` 为空。字符串名称重载产生的临时 key 只在操作期间保活，不加入宿主持久根，用户无须释放这些内部 key。

`call_member(receiver, name, arguments)` 与脚本 `receiver.name(arguments...)` 共用成员解析：先查 field/method，缺失时调用 `__get`；取得的值可以是 Function、CFunction 或带 `__call` 的对象。只有与已声明 method 同名的实例字段及 method 本身会注入 receiver；普通字段、Class 静态字段和 `__get` 返回值不额外接收 receiver。如果字段中的 callable 对象覆盖了 method，其 `__call` 参数依次是 callable 对象自身、被覆盖 method 的 receiver、调用处实参。`member/assign` 仍然不触发元方法。

`arithmetic` 支持加、减、乘、除、整数除和模，`bitwise` 支持按位与、或、异或和左右移位，`unary` 支持正、负、按位取反和逻辑非，`compare` 支持六种比较。这些接口与 VM 指令使用同一套类型检查和元方法规则，宿主不需要取出底层 `Value` 自行计算。成功时 `values()` 恰有一个结果，运行时错误则通过 `CallResult::error()` 返回：

```cpp
alang::CallResult sum = runtime.arithmetic(
    alang::ArithmeticOperation::Add, runtime.integer(20), runtime.integer(22));
alang::CallResult bits = runtime.bitwise(
    alang::BitwiseOperation::And, runtime.integer(12), runtime.integer(10));
alang::CallResult negative = runtime.unary(
    alang::UnaryOperation::Negative, runtime.integer(42));
alang::CallResult less = runtime.compare(
    alang::ComparisonOperation::Less, runtime.integer(1), runtime.integer(2));
```

当前 VM 已支持相应的 `__band`、`__bor`、`__bxor`、`__shl`、`__shr`、`__pos`、`__neg`、`__bnot` 和 `__not` 元方法，因此宿主接口也会触发它们；元方法缺失时沿用脚本侧的类型错误或默认真值规则。

宿主需要与脚本条件完全相同的真值判断时调用 `VM::to_bool(value, result)`；它会按对象自身、所属 Class 和基类链查找 `__bool(self)`，要求元方法返回 Bool，失败时返回 `false` 并在当前 Thread 上设置错误。独立的 `bool_eval` 只执行不调用脚本的内建转换，不分派 `__bool`，不适合替代脚本条件语义。

## Thread 和迭代器

`current_thread()` 返回当前主 Thread 的 Value。`create_thread(function)` 创建 Ready Thread，`run_thread(thread, arguments)` 第一次运行时将参数交给入口 closure；yield 或最终 return 的零个、一个或多个值都原样出现在 `CallResult::values()` 中。当前语言语义不允许向 Suspended Thread 的恢复过程传参，因此第二次及后续 `run_thread` 不应传 arguments。Thread 运行失败时，Error 保存在该 Thread 中，同时作为失败的 `CallResult::error()` 返回；即使随后清除 Thread 错误或回收 Thread，仍存活的结果也会保活 Error。

脚本通过 `worker.error()` 读取保存的 Error；没有错误时返回 `null`，读取不会清除错误。宿主也可以调用 `runtime.call_member(worker, "error")`，底层 C++ 使用 `Thread::error.as_value()`。脚本的 `worker.run()` 在 worker 失败时仍返回零个值，不把错误传给调用方；需要检查 `worker.error()`，或显式用 `error.raise(worker.error())` 重新抛出。

宿主迭代使用与 `for` 完全相同的准备过程：

```cpp
alang::CallResult prepared = runtime.prepare_iterator(iterable);
alang::Value iterator = prepared.values()[0];
alang::Value callable = prepared.values()[1];

for (;;) {
    alang::CallResult item = runtime.iterator_next(iterator, callable);
    if (!item || item.values().empty()) {
        break;
    }
    // item.values() 保留并保活迭代器本次返回的所有值。
}
```

`prepare_iterator` 会执行一次 `__iter` 并缓存最终 callable，避免每轮重新查找 `__call`。`iterator_next` 以“零返回值”作为结束标记；返回一个 `null` 仍然是一项有效结果。整个遍历期间保留 `prepared`，由它保活 iterator/callable；每轮的 `item` 析构时自动释放本轮结果根。若要在本轮之外保存某个值，应调用 `root_value` 或将其写入其他可达对象。
