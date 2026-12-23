# alang 调试器使用指南

alang 目前提供三层调试能力：

1. `alang.exe -d`：可直接使用的命令行交互调试器；
2. `alang::Debugger`：嵌入式 C++ 程序可以挂接到 Thread 的调试器；
3. `DebugFrameView`、instruction hook 和脚本 global `debug`：用于实现自定义调试前端或在脚本中检查调用帧。

`alang::Debugger` 和脚本中的 `debug` 是两个不同的入口。前者是 C++ 类型，拥有交互输入输出和断点、单步状态；后者是冻结的脚本 global，目前只提供 `getlocal` 和 `getupvalue`，不提供 `read`、`write` 或运行控制。

## 使用命令行调试器

先构建解释器：

```powershell
.\build.ps1 -Target alang
```

用 `-d` 调试文件或命令行源码：

```powershell
.\build\alang.exe -d path\to\program.al arg1 arg2
.\build\alang.exe -d -c "var value = 40; print(value + 2)"
```

源码会先完成解析和编译。调试器随后在 chunk 第一条字节码执行前暂停，并显示源码名、行号、函数名和函数内 PC：

```text
Stopped at path\to\program.al:1 in chunk (pc 0)
(alangdb)
```

`-d` 不能和只反汇编、不执行程序的 `-s` 同时使用。解析或编译错误发生在调试器挂接之前，因此不会进入交互提示符。

程序的 `print` 默认写入 stdout，调试提示与命令结果默认写入 stderr。终端中通常会同时看到两者；嵌入式宿主可以将它们重定向到不同位置。

## 交互命令

| 命令 | 简写 | 作用 |
| --- | --- | --- |
| `continue` | `c` | 继续运行，直到断点、运行结束或运行时错误 |
| `next` | `n` | 执行到当前脚本调用帧的下一源码行；当前行调用的函数会被越过 |
| `stepi` | `si` | 精确执行一条字节码，然后再次暂停 |
| `step` | `s` | 当前行调用脚本函数时进入该函数，否则执行到下一源码行 |
| `finish` | `f`、`out`、`o` | 运行到当前脚本函数返回调用方 |
| `print name` | `p name` | 查看一个 local、upvalue 或 global |
| `print` | `p` | 列出当前帧可见的 local 和 upvalue |
| `break line` | `b line` | 设置或取消当前 source 的行断点 |
| `break source:line` | `b source:line` | 设置或取消指定 source 的行断点 |
| `break` | `b` | 列出所有断点 |
| `help` | `h`、`?` | 显示命令帮助 |

命令参数之间可以使用空格或 Tab。空行不会重复上一条命令，只会再次显示提示符。输入到达 EOF 时，调试器会自动从当前 Thread 分离并让程序继续执行。

### 查看变量

`p name` 按以下顺序查找：

1. 当前源码位置可见的 local；
2. 当前 closure 捕获的 upvalue；
3. VM global。

例如：

```text
(alangdb) p value
value = 42
(alangdb) p string
string = class string
```

不带名称的 `p` 只列出当前帧的 local 和 upvalue，不会列出全部 global。变量显示遵循运行时的普通值格式，例如 `null`、数值、字符串、Class、Object 和函数。

当前命令只接受单个变量名，不求值 `a + b`、`object.name` 或函数调用等表达式，也不能修改变量。当前还不支持调用栈选帧，因此交互命令始终查看最内层正在执行的字节码帧。

### 设置断点

断点由“source name + 源码行号”标识。再次输入相同位置会取消断点：

```text
(alangdb) b 12
Breakpoint set at path\to\program.al:12
(alangdb) b 12
Breakpoint removed at path\to\program.al:12
```

`b source:line` 可以提前为其他源码单元设置断点。在 Windows 路径中可以保留盘符，例如 `b D:\code\module.al:20`；调试器使用最后一个冒号分隔行号。source 必须与编译单元保存的 source name 一致：`loadfile` 加载的文件使用规范化的绝对路径，未显式命名的 `loadstring` 使用 `<dostring:N>`。

设置断点时不会验证该行是否包含可执行字节码。空行、注释行或没有对应指令的行可以被记录，但运行时不会命中。

同一源码行可能生成多条字节码。普通源码行断点、`n` 和 `s` 会避免在顺序执行的同一行反复暂停；循环或跳转重新进入该行时仍可再次命中。需要观察行内每条指令时使用 `si`，暂停信息中的 `pc` 可以区分具体指令。

### 单步语义

- `n` 是源码行级 step-over。进入被调用脚本函数期间不会暂停，返回当前帧后在下一源码行停下。
- `s` 是源码行级 step-into。如果当前行调用脚本函数，会在被调函数第一个有源码行的位置暂停；当前行没有脚本调用时等同于执行到下一源码行。
- `si` 是字节码级单步。调试器在指令执行前暂停，因此从 `pc 0` 输入 `si` 后通常会在 `pc 1` 再次暂停。
- `f` 是 step-out。它等待当前字节码调用帧退出，再在调用方恢复执行的位置暂停。在最外层 chunk 使用时，程序可能直接运行结束而不再出现提示符。

CFunction 不算作可进入的脚本帧。不过，如果 CFunction 同步回调了脚本函数，`s` 仍可以在新增的字节码帧中暂停。单步过程中若先命中显式断点，断点优先，并结束当前单步计划。

## 在 C++ 宿主中使用内置调试器

`Debugger` 的声明位于 `alang/debug.h`。在调用 closure 前，将它挂接到准备执行的 Thread：

```cpp
#include "alang/debug.h"
#include "alang/embed.h"
#include "alang/vm.h"

alang::VM machine;
alang::Runtime runtime(machine);
alang::Value chunk = runtime.compile(R"(
    var value = 40
    value = value + 2
    print(value)
)");

alang::Debugger debugger(debug_input, debug_output);
debugger.attach(*runtime.vm().current_thread());
alang::CallResult result = runtime.call(chunk);
debugger.detach();
```

构造参数是标准 C `FILE*`：第一个用于读取调试命令，第二个用于输出提示和调试结果。默认值分别是 `stdin` 和 `stderr`。`Debugger` 只借用流，不会关闭它们；宿主必须保证流在调试器使用期间有效。文件、管道、临时文件或能表现为 `FILE*` 的宿主桥接都可以使用。

调试流与 Runtime 的脚本流相互独立。`Runtime::set_input`、`set_output` 和 `set_error_output` 控制脚本 I/O，不会改变已经构造的 `Debugger`；如果希望两者共享或分离输出，应显式传入相应的流。

`attach` 会先从旧 Thread 分离，再覆盖目标 Thread 当前的 instruction hook，在入口处重新暂停，并清除未完成的单步计划；已经在这个 `Debugger` 中设置的断点会保留。`detach` 只在当前 hook 仍属于该调试器时移除它。析构函数也会自动调用 `detach`，但 `Debugger` 对象仍应至少存活到 `Runtime::call` 返回。

一个 `Debugger` 同时只挂接一个 Thread。脚本通过 `thread.create` 创建的新 Thread 不继承父 Thread 的 hook；如果需要调试它，宿主必须显式把调试器挂接到该 Thread，或为多个 Thread 分别维护调试状态。

## 使用 `Debugger::read` 和 `Debugger::write`

`read` 和 `write` 是公开成员，使用构造 `Debugger` 时传入的 input/output。内置 `(alangdb)` 命令循环本身也调用它们，因此公开接口不会改变 `alang.exe -d` 的交互方式。

```cpp
alang::Debugger debugger(command_input, command_output);

debugger.write("(my-debugger) ");
std::string command;
switch (debugger.read(command)) {
    case alang::Debugger::ReadResult::Line:
        // command 不包含行尾 CR/LF
        break;
    case alang::Debugger::ReadResult::End:
        // 正常 EOF
        break;
    case alang::Debugger::ReadResult::Error:
        // 输入流错误或 input == nullptr
        break;
}
```

`read` 的行为如下：

- 每次调用前清空目标字符串；
- 读取任意长度的一整行；
- 移除末尾 LF，以及 LF 前可选的 CR；
- EOF 前存在没有换行符的最后一行时，先返回 `Line`，下一次调用再返回 `End`；
- input 为 `nullptr` 或标准 C 流报告错误时返回 `Error`。

`write` 原样写入文本，不自动添加换行，并在成功后立即 flush，因此适合输出交互提示符。写入和 flush 都成功时返回 `true`；output 为 `nullptr` 或发生 I/O 错误时返回 `false`。即使只想使用这两个 I/O 方法，也不需要调用 `attach`。

这两个方法只负责文本传输，不会自行解析命令、设置断点或推进 VM。宿主实现自定义调试器时，需要把它们与 Thread instruction hook、`get_debug_frame` 以及自己的断点和单步状态组合起来。

## 实现自定义 C++ 调试前端

每条字节码执行前，VM 都会检查当前 Thread 的 `debug_hook`。下面是一个最小骨架，它在每条指令前输出 PC 并等待宿主命令：

```cpp
#include "alang/debug.h"

#include "alang/vm.h"

void instruction_hook(alang::VM&, alang::Thread& thread, void* context) {
    auto& io = *static_cast<alang::Debugger*>(context);
    alang::DebugFrameView frame;
    if (!alang::get_debug_frame(thread, 0, frame)) {
        return;
    }

    io.write("paused at pc " + std::to_string(frame.pc()) + "\n(customdb) ");
    std::string command;
    if (io.read(command) != alang::Debugger::ReadResult::Line || command == "continue") {
        thread.debug_hook = nullptr;
        thread.debug_hook_context = nullptr;
    }
}

alang::Debugger io(command_input, command_output);
alang::Thread& thread = *runtime.vm().current_thread();
thread.debug_hook = instruction_hook;
thread.debug_hook_context = &io;
alang::CallResult result = runtime.call(chunk);
thread.debug_hook = nullptr;
thread.debug_hook_context = nullptr;
```

这是 I/O 和 hook 的组合示例，不是完整调试器：未实现源码行去重、断点、单步深度和异常安全清理。自定义 hook 与内置 `Debugger::attach` 使用同一个 Thread 槽位，不能同时安装；调用 `attach` 会替换自定义 hook。

生产代码应在所有退出路径恢复 hook，并且只在 `thread.debug_hook` 和 `debug_hook_context` 仍指向自己时清理，避免覆盖后来安装的调试器。hook 在字节码执行前同步运行，长时间阻塞会暂停该 Thread 的执行。

## 读取调用帧、local 和 upvalue

`get_debug_frame(thread, level, view)` 提供最内层到外层的只读字节码帧视图：

```cpp
alang::DebugFrameView frame;
if (alang::get_debug_frame(thread, 0, frame)) {
    std::size_t pc = frame.pc();
    const alang::CompiledUnit* unit = frame.unit();
    const alang::FunctionPrototype* function = frame.prototype();

    for (std::size_t i = 0; i < frame.local_count(); ++i) {
        alang::StringValue name;
        alang::Value value = alang::Value::null();
        if (frame.get_local(i, name, value)) {
            // 使用 name 和 value
        }
    }
}
```

`level == 0` 表示最内层活动字节码帧，数值增大时向调用方移动。CFunction 帧不占 level，因此从 CFunction 内检查时，level 0 仍然是调用它的脚本帧。View 还提供 closure、CompiledUnit、FunctionPrototype、PC 和 FP；local 只包含当前位置词法可见的具名变量，编译器临时寄存器不会暴露。upvalue 同时支持 open、closed 和多级转发状态。

`DebugFrameView` 是对当前 Thread 执行状态的借用视图，适合在 hook 或暂停期间同步读取。不要在继续执行、栈变化或 GC 之后长期保存其中的裸指针；需要跨越执行保存对象值时，应通过嵌入 API 的 `Runtime::root_value` 注册宿主根，使用完后调用 `release`。

## 脚本侧 `debug` global

脚本可以检查调用它的字节码帧：

```alang
fun inspect() {
    var local_name, local_value = debug.getlocal(0, 0)
    var upvalue_name, upvalue_value = debug.getupvalue(0, 0)
}
```

- `debug.getlocal(level, index)` 返回当前位置可见的第 `index` 个具名 local 的 `name, value`；
- `debug.getupvalue(level, index)` 返回 closure 的第 `index` 个 upvalue 的 `name, value`；
- level 和 index 都从 0 开始；
- 帧或变量不存在时返回零个值，普通多重赋值会按照语言规则把缺少的结果补成 `null`；
- 两个接口都只读，不能修改 local 或 upvalue。

脚本 `debug` global 不负责 CLI 的交互命令，也没有 `read/write`。交互 I/O 只属于 C++ `alang::Debugger` 对象。

## 当前限制

- 不支持任意表达式求值和变量修改；
- 不支持调用栈列表与交互式选帧；
- 不支持条件断点、数据断点和 watch expression；
- 不支持 Call、Return、Line、Count 等通用事件 hook，当前 hook 粒度是每条字节码；
- 新建 Thread 不自动继承调试器；
- 内置调试器的断点和单步控制尚未作为独立的公共 C++ 命令 API 暴露，自定义前端需要自行维护这些状态。

运行时 Error 本身会保存稳定的调用栈快照。程序因错误退出后，即使执行栈已经展开，宿主仍可以通过 `CallResult::error_trace()` 或 Error Object 的 `trace()` 获取错误位置和调用链；这与交互调试器暂停期间读取的活动帧是两套互补机制。
