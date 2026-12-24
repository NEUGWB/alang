# 标准库结构与实现优先级

标准库采用“核心运行时 + 可选原生扩展”的结构。`src/alang/` 只保存 Value、GC、Compiler、VM、基础类型及必须存在的内建能力；`src/stdlib/` 保存可以独立注册的库。标准库通过现有 CFunction、Class、Object 和 GC 接口扩展脚本，不为了某个库增加 `ValueType` 或专用字节码。

## 加载接口

嵌入程序可以一次加载当前实现的全部标准库：

```cpp
#include "alang/vm.h"
#include "stdlib/stdlib.h"

alang::VM vm;
alang::register_standard_library(vm);
```

`register_standard_library(VM&)` 应在编译引用标准库 global 的代码之前调用，并且每个 VM 只调用一次。`alang.exe` 默认调用该入口。裸 `VM` 仍只注册核心内建能力，嵌入程序可以不加载标准库，也可以直接包含具体库的头文件并调用 `register_xxx(VM&)`，只开放所需能力。

当前 `register_standard_library` 加载已经实现的 `array`、`bytes`、`io`、`math`、`os`、`range` 和 `time`。String 是核心 `Value` 类型，其 Class 和成员分派仍由 VM 初始化；以后若拆分字符串的高级工具函数，也不能让基础 String 值依赖可选标准库。新增库时应把实现放在 `src/stdlib/<name>.h/.cpp`，提供独立的 `register_<name>(VM&)`，并在 `src/stdlib/stdlib.cpp` 的全量入口中注册。

`register_standard_library` 是便利入口，不是安全沙箱。宿主若不希望脚本访问文件、环境变量或其他系统资源，应使用单项注册入口建立能力白名单，而不是先全量加载再删除 globals。

## 整数迭代器 range

`range(stop)`、`range(start, stop)`、`range(start, stop, step)` 返回单次遍历的惰性 CFunction 迭代器，可以直接交给 `for` 或 `array.from`。包含 start，不包含 stop；默认 start 为 0，step 为 1：

```alang
for (value in range(4)) { print(value) }          # 0, 1, 2, 3
for (value in range(2, 7, 2)) { print(value) }    # 2, 4, 6
for (value in range(5, 0, -2)) { print(value) }   # 5, 3, 1
var values = array.from(range(3))              # [0, 1, 2]
```

所有参数必须是 Int，step 不能为 0（即使区间为空也报错），不接受 Float、Bool 或显式 null 代替默认值。正步长要求当前值小于 stop，负步长要求当前值大于 stop；不满足时立即结束，因此反方向的区间不会自动更改步长。计算始终使用 int64，不经过 double；下一步超出 int64 可表示范围时结束，不回绕、不继续循环。

迭代器只保存当前位置、终点和步长，不预先分配元素。每次调用产出一个整数，耗尽后每次都返回零个值；单值调用上下文仍会按普通规则把零返回值补为 null。同一个迭代器再次传给 `for` 会从剩余位置继续，需要重新遍历时重新调用 `range(...)`。多个 `range(...)` 结果的状态互不影响。

C++ 可通过 `#include "stdlib/range.h"` 和 `register_range(vm)` 只注册此功能；也可直接调用 `make_range(vm, stop)` 或 `make_range(vm, start, stop, step)`，不要求先注册 global。工厂返回普通 GC Value，调用方必须在下一次 VM 分配前将它放入根或 VM 栈；C++ 传入零步长时抛出 `std::invalid_argument`。`range` 不依赖 Array，也没有新增 ValueType、Class 或字节码。

`for` 的循环变量每轮是独立绑定：同一轮创建的闭包共享这个绑定并能看到本轮的修改，不同轮的闭包互不影响。正常轮尾、continue、break、return 都会在需要时关闭 upvalue；没有捕获则不生成关闭指令。外部变量仍按原有词法规则共享，yield 暂停也不会提前关闭当前绑定。

## 高优先级库

以下五项都是标准库的高优先级工作：

1. **`math`（基础版本已完成，包含随机数）**：已封装标准 C 浮点数学函数、常量、数值分类和随机数能力。随机数属于 `math`，不另建 `random` 库；每次向 VM 注册时创建独立的 `mt19937_64` 状态，不使用进程级 `rand/srand`。
2. **`io`（最小版本已完成）**：使用标准 C `FILE*`、`fopen`、`fread`、`fwrite`、`fseek`、`ftell`、`fflush` 和 `fclose` 实现文件与标准流，不使用 C++ iostream。`io.open(path, mode)` 的 mode 采用标准 C `fopen` 字符串；`io.stdin`、`io.stdout`、`io.stderr` 是不可关闭的借用流。文件实例提供 `read(size)`、`write(value)`、`seek(offset [, origin])`、`tell()`、`flush()`、`close()`、`eof()`、`error()` 和 `clearerr()`；origin 使用 `io.seek_set/seek_cur/seek_end`。`read` 返回 `bytes`，到达 EOF 时可能比请求值短；`write` 接受 String 或 Bytes 并返回实际字节数。io 不解释数值和端序，结构化数据由 Bytes 自己的读写接口处理。显式打开的文件由 `close()` 释放，遗漏时由 GC 析构兜底。
3. **`bytes`（基础版本已完成）**：可变字节缓冲区已经作为标准库原生 Object 实现，没有恢复为核心 `ValueType`。当前提供长度、实例端序查询、扩缩容、清空、String／十六进制文本显式转换，以及定长整数和 IEEE-754 浮点读写。每个实例在创建时固定为小端或大端，所有读写自动处理与宿主机端序的差异；默认使用 `bytes.native_endian`，处理固定格式或网络协议时可以显式指定端序。后续配合 `io` 的实际需求再增加切片、块复制、填充和追加，不提前扩大接口。
4. **`time`（基础版本已完成）**：当前提供高精度 Unix 墙上时间戳、本地／UTC 日历结构转换、UTC offset 查询和基于 `strftime` 的格式化。日历对象内部保留输入时间戳的小数部分，但公开日历字段与格式化仍为整秒精度。Unix 时间戳本身不携带时区，时区差异只在结构转换时出现。单调时钟、休眠和解析留待后续；测量耗时必须使用未来的单调时钟接口，不能使用可能被系统校时调整的墙上时钟。
5. **`os`（基础版本已完成）**：提供进程退出、shell 命令执行、只读环境变量和当前目录查询，以及最小文件系统与纯路径操作。文件内容读写仍属于 `io`。`exit` 和 `exec` 具有进程级外部副作用，文件系统操作也不受 VM 隔离；不可信脚本或嵌入场景应选择不注册整个 `os` 库。

这些库先采用普通 Object/Class 字段和 CFunction 接口，不提前设计新的导入语法。模块缓存和文件搜索等上层能力以后仍可建立在 chunk loader 之上，与标准库的注册边界相互独立。

## 当前目录

```text
src/
├── al/                 # alang.exe 命令行入口
├── alang/              # 语言核心与必要内建类型
└── stdlib/
    ├── array.h/.cpp    # 可选原生 Array
    ├── bytes.h/.cpp    # 可变二进制缓冲区与定长数值读写
    ├── io.h/.cpp       # 标准 C FILE 文件与标准流封装
    ├── math.h/.cpp     # C 数学函数、常量与 VM 本地随机数
    ├── os.h/.cpp       # 进程、环境、文件系统与路径操作
    ├── range.h/.cpp    # 左闭右开的惰性整数迭代器
    ├── time.h/.cpp     # Unix 时间戳、日历结构与格式化
    └── stdlib.h/.cpp   # 全量标准库加载入口
```

构建产物 `alang.lib` 目前同时打包核心和已实现的标准库代码，但依赖方向仍是 `stdlib -> alang`：核心 VM 不包含或调用 `stdlib` 的注册函数。这样既保持单个静态库易于使用，也允许宿主决定实际向每个 VM 注册哪些库。
