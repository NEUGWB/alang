# alang 实现路线图

当前执行核心已经具有表达式、控制流、块级词法作用域、闭包、多返回值、Lua 式变参、Class/Object、单继承链、CFunction、原生 Array、支持 `yield` 的有栈 Thread 和追踪式 GC。下面只把尚未完成的工作纳入优先级；已经完成的 scope、upvalue 关闭和寄存器复用单列为基础，不再占据待办序号。同一优先级内按建议实施顺序排列，但修复正确性问题始终可以打断功能开发。

2026-12-23：结合 PvZ 实际迁移，近期实施顺序以[迁移后实施计划](post-migration-plan.md)为准。`CallResult` 独立 GC 指针数组保活、词法与多行书写、普通 chunk 文件 import 已完成；接下来完善数值转换、原生绑定和宿主加载接口。VM 不做跨线程停止、指令预算或显式 Thread 关闭；本页保留长期主题与历史设计约束。

## 已确定的取舍

- 暂不处理整数溢出，也不把它设计成语言异常或运行时错误；算术错误中只保留除零错误。是否定义固定的回绕结果以后再决定，当前路线图不包含大整数或溢出异常。实现层仍应避免让宿主 C++ 的未定义行为破坏 VM，但这属于底层实现细节，不改变语言层“不报告溢出错误”的约定。当前 VM 对 `INT64_MIN / -1` 和 `-INT64_MIN` 仍有显式保护并报告 overflow，这是现有实现与目标约定的已知差异；以后整理算术实现时移除，不把它单列成新功能。
- 词法表允许提前保留尚未实现的关键字、关键字运算符和符号运算符。当前语言远未定型，不安排专门工作把词法表收缩到解析器已经支持的子集。
- 不计划增加数组字面量。`array.create(1, 2, 3)` 直接创建并填充数组，作为 `[1, 2, 3]` 的替代形式；`array.create()` 创建空数组。
- 不计划增加独立构造函数语法。当前使用显式 `object.init(...)`；若以后需要自动构造行为，优先通过元方法接入 `new`。
- 函数和变量仍可以按定义顺序绑定，前向引用不是当前必须支持的能力。静态类型与赋值类型检查也不是动态运行时的前置条件，可以以后作为独立 lint 或可选分析层实现。
- Thread 首次启动已经可以用 `run(arguments...)` 给入口 closure 传参；暂停后的恢复参数现阶段可以通过 Thread Object 的动态 fields 传递，因此“把 `yield` 变成表达式并让下一次 `run(arguments...)` 返回到暂停点”是便利性增强，不阻塞协程的实际表达能力。
- GC 阈值已计入对象本体、尾随存储和 Array/Bytes 的 `SlotBufferObject` capacity；`fields`/`methods` 等 STL 容器、Thread 栈和编译期临时容器的外部分配仍未计入。现状与取舍见[内存与 GC 分配方式](memory-management.md)；后续是否继续扩展计量以实测内存压力为准。

## 优先级定义与已完成基础

| 级别 | 含义 | 当前范围 |
| --- | --- | --- |
| P0 | 下一阶段必须先稳定的核心 | 对象协议、运行时正确性与压力测试 |
| P1 | 形成可用多文件语言和可调试运行时的主线 | local 调试元数据、Debug Hook、模块、源码位置与调用栈 |
| P2 | 扩展语言表达能力和日常可用性 | 异常、容器迭代、完整协程协议、标准库 |
| P3 | 不阻塞语义的优化与工具 | 字节码优化、GC 计量、lint/LSP、语法糖 |

近期已经完成且后续设计可以依赖的基础包括：

- 块级词法作用域，以及 Block、`if`、`while` 中 local 的可见性和遮蔽规则；
- 按需生成 `CloseUpvalues`，并覆盖块尾、循环控制、`return` 和运行时错误展开；
- scope 结束后的 local 槽复用，以及表达式 checkpoint 驱动的临时寄存器复用；
- 独立 `CompiledUnit`、可重复编译的 chunk closure、函数级字节码和 GC 管理的代码生命周期；
- 单继承链、显式 receiver、Lua 式变参和多返回值；
- 有栈 Thread 的创建、运行、暂停、恢复、递归调用现场保存和 GC 追踪。

## P0：对象协议与运行时正确性

1. **分阶段建立魔术方法／元方法协议**（较大难度）

   统一协议查找与调用入口、算术、比较、可调用对象、迭代以及成员缺失的 `__get`／`__set` 已经接入，避免了各类操作各自维护字符串查找逻辑。剩余第一阶段重点是通用 `object[index]` 与 `object[index] = value`，让 Array、String、未来的 Map 和用户 Class 复用同一语法；随后再补布尔转换、字符串表示／打印和可选的自动 `new` 初始化协议，不引入独立构造函数语法。每个阶段仍要明确继承链查找顺序、Object field 与 Class method 的遮蔽关系、Function/CFunction receiver 约定、协议缺失时的错误，以及防止协议分派无限递归的方法。

2. **建立运行时不变量和压力测试层**（新增，持续工作）

   在继续扩大协议和模块边界前，为 GC、调用帧、open/closed upvalue、Thread 切换和运行时错误展开建立可重复的压力测试。重点包括把 GC 阈值压到接近“每次分配都收集”、在 Class／Object／Array／Closure／Thread 间制造循环引用、让 closure 跨 Thread 持有 open upvalue，以及在嵌套 CFunction、字节码函数和 Thread 中触发错误。调试构建应为栈区间、frame pointer、返回值区、`CompiledUnit` 所有权和 Thread 状态转换增加断言。这里的目标是尽早发现悬空对象、漏根、错误栈搬运和状态机非法转换，不要求先设计新的语言语法。

## P1：调试、诊断与多文件主线

3. **调试变量元数据与 Debug Hook**（进行中，中等难度）

   local 调试元数据已经完成，不改 VM 分派循环。每个具名 local 记录 `name`、`slot`、`start_pc`、`end_pc` 和 `scope_depth`；参数、普通 `var`、`for` 变量、Class 名称、嵌套遮蔽、兄弟 scope slot 复用和匿名函数均已有测试。编译器隐藏 iterator、调用结果区和表达式临时寄存器不进入调试表，长名字作为 `StringValue` 由 `CompiledUnit::trace()` 标记。

   只读 `DebugFrameView` 与脚本入口 `debug.getlocal(level, index)`、`debug.getupvalue(level, index)` 已经完成，可还原当前及历史字节码帧的 closure、PC、FP、可见 local 以及 open/closed/多级转发 upvalue。Thread 的可空取指 hook、宿主 `Debugger`、CLI `-d`、源码行断点、local/upvalue/global 变量打印，以及源码行 step over、字节码 step、step into、step out 已经完成；暂停状态独立于协程 `yield`。下一步补通用 Call/Return/Line/Count 事件 hook 和选帧，并让调用栈格式化逐步复用 `DebugFrameView`。调试子路线按重要程度实施：

   | 顺序 | 能力 | 级别 | 约束与目的 |
   | ---: | --- | --- | --- |
   | 1 | local 名字、slot 与 PC 生存区间 | 已完成 | 寄存器复用后的变量身份可恢复；未改变字节码执行 |
   | 2 | 只读 frame/local/upvalue/global 查看 API | P1，部分完成 | frame/local/upvalue 与脚本查看已完成；global 待直接复用现有名字表 |
   | 3 | C++ `Call`／`Return`／`Line`／`Count` hook | P1 | hook 属于 Thread；关闭时只保留一个易预测分支；第一版禁止重入脚本和 `yield` |
   | 4 | 源码断点与暂停／恢复 | 基础完成 | `Debugger` 用 source name + line 匹配，CLI 支持 `p/c/b`；后续补选帧和条件断点 |
   | 5 | step into／over／out 与字节码单步 | 已完成 | 基于源码行、函数内 PC 回跳和字节码调用深度实现，断点可中断单步计划 |
   | 6 | 修改 local/upvalue 与受控表达式求值 | P3 | 写入必须遵守 open/closed upvalue 和 GC 根规则；表达式求值涉及重入，晚于只读调试 |
   | 7 | 脚本级 hook、远程调试协议与 IDE 适配 | P3 | 核心只提供稳定事件和检查 API，传输协议及 UI 不进入 VM 核心 |

   Line hook 不能只比较“本次行号是否不同于上次”：循环回跳可能再次进入同一源码行。触发条件至少包括行号变化、PC 向后跳转和函数切换。Call/Return 必须覆盖字节码函数与 CFunction，但 hook 回调自身不产生递归 hook。第一版预计约 2–4 天，其中 local 元数据和只读 frame API 约 1–2 天。

4. **模块与加载**（中等到较大难度）

   模块底层统一采用现有 chunk Closure，不增加 Python 式 Module 编译模式、专用 ModuleObject 或模块变量字节码。`import(path)` 已按普通 chunk 编译并执行文件，要求显式返回普通 Object 作为 exports；模块私有状态使用 chunk local，导出函数通过现有 closure 捕获。基于导入者的相对路径、规范化缓存键、VM GC 保活、失败重试和循环检测已完成。后续工作是宿主源码加载接口、资源包/内存来源和进一步的诊断；以后确有需求时，可由加载器预创建普通 Object 并通过 chunk 的 `...` 传入以支持半初始化 exports。完整决策见 [`module-design.md`](module-design.md)。

5. **源码位置、函数身份与调用栈**（中等难度）

   基础位置、函数身份与只读调用栈已经完成：Token/AST 保存起始行列，`CompiledUnit` 保存真实文件名或 `<dostring:N>` 虚拟来源名，函数原型保存诊断名称并为每条字节码保存行号，运行时错误可报告 `source:line`，并在错误展开前记录命名函数、匿名函数、chunk 和 CFunction 边界；worker Thread 的 traceback 保存在其自身错误中。下一步把位置扩展为完整 source span，并确定 CFunction 注册名称和嵌套 `thread.run` 是否需要额外记录跨 Thread 的发起者链。行号表目前按每条指令保存一个 `uint32_t`，待语义稳定且内存数据证明有必要时再压缩。完成这些基础后再实现语言级异常，避免异常对象以后再次更换诊断表示。剩余预计约 1–3 天。

## P2：语言能力与可用性

6. **结构化错误与异常处理**（较大难度）

   统一 Error Object 与 `error.raise()` 已完成：内建错误和脚本显式错误共用消息、结构化 frames、格式化 trace 与调用链展开。下一步实现 `try/catch/finally`，并规定异常穿过 CFunction、Thread 边界和模块初始化时的行为；`finally`、upvalue 关闭、Thread dead/error 状态与宿主 C++ 异常安全需要共用一套展开规则。

7. **Map 与内置类型迭代器**（中等难度）

   语言级 `for (... in ...)`、`__iter` factory、callable iterator / 零返回值结束协议，以及 Array 原生 iterator 已完成。剩余工作是在 P0 的通用下标协议之上实现原生 Map，并为 String 和 Map 提供相同协议的内置 iterator。第一阶段使用 `array.create(...)` 和 `map.create(...)` 即可，Map 字面量不作为这项能力的前置条件。

8. **完整协程交互协议**（中等难度）

   保留现有 fields 传参能力，同时把 `yield` 扩展为可接收多值结果的表达式：Ready Thread 的 `run(arguments...)` 把参数交给入口 closure，Suspended Thread 的 `run(arguments...)` 把参数写回上一次 `yield` 的结果区；数量不匹配沿用多返回值的截断和补 `null` 规则。之后再评估取消／关闭、错误传播策略，以及允许 CFunction 通过 continuation 安全 yield。恢复值应直接写入暂停帧的连续栈区，不能覆盖当前函数最初保存的 `varargs`。

9. **标准库与宿主扩展边界**（高优先级，持续工作）

   高优先级库是 `math`（随机数也包含在该库中）、`io`、`bytes`、`time` 和 `os`；`math` 的标准 C 数学函数、常量、数值分类和 VM 本地随机数基础版本，`bytes` 的可变缓冲区、String／十六进制转换和定长数值读写基础版本，基于标准 C `FILE*` 的 `io` 最小版本，`time` 的 Unix 时间戳、日历结构转换和格式化基础版本，以及 `os` 的进程、环境、文件系统和路径操作基础版本已经完成。后续按实际需求补充 Bytes 块操作、更高层文本 I/O，以及 time 的单调时钟、休眠和解析。原生类型继续采用独立 `register_xxx(VM&)` 入口，不让 VM 核心依赖具体扩展；嵌入程序可用 `register_standard_library(VM&)` 加载全部，也可按能力白名单只注册单个库。目录边界、加载约定和各库职责见 [`standard-library.md`](standard-library.md)。

10. **REPL**（基础版本完成）

   基础版本已经使用独立环境对象实现跨输入持久名称、表达式回显、多行未完成输入、错误恢复和 `<repl:N>` 源码位置；REPL 环境不污染 VM globals，闭包和 Class method 可以跨输入访问它。后续仅按需要增加行编辑、历史记录、补全、保存／加载会话和 REPL 调试器集成，不把这些交互层功能放进 Parser 或 VM 核心。

## P3：优化、工具与可选语法

已完成优化、基准数据、测量约定和后续性能工作顺序统一记录在 [`performance.md`](performance.md)；本节只保留与整体功能路线相关的摘要。

- **代码生成优化：** 在证明右值不会读取尚未完成初始化的新声明时省略默认 `null` 写入；为不逃逸 closure 做 close 消除；继续通过基准测试决定常量折叠和其他特化是否值得。小整数使用 `LoadInt` 缩小常量池；减法和比较的立即数融合因收益较低已经撤销，数据记录在性能文档中。`var x = x`、同一条多变量声明中的互相引用和命名函数递归必须保留当前可见性。
- **GC 与内存优化：** Array/Bytes 的 GC 缓冲区、长 String 和 `CompiledUnit` 的尾随空间已经计量；剩余的 Map、Thread 栈等外部分配是否纳入阈值要以数据为准。只有停顿或吞吐成为问题时才评估增量式／分代 GC。显式 chunk 卸载不是当前需求，`CompiledUnit` 继续由 closure、Class 和其他持有者的可达性决定生命周期。
- **超长函数字节码：** 为无条件跳转新增 `[opcode:6][Bx:26]` 的 `iBx` 格式。条件长跳转优先采用 Lua 风格的 `TestFalse A` / `TestTrue A` 加 `Jump iBx`，或只对超范围目标做长跳转展开和指令布局松弛；不采用额外 `Push A` 后读取物理栈尾的方案，因为它会增加 Value 复制、分派和栈平衡约束。
- **寄存器宽度：** 当前 8 位寄存器字段限制一个函数在任一时刻最多使用 256 个物理 local 槽。scope 和表达式复用已经避免槽数随源码长度单调增长；只有同时存活的具名 local、超大参数／结果区或深层右嵌套表达式触及限制时，再评估宽指令或编译期 spill，不提前扩大所有指令。
- **分析与编辑器工具：** AST 静态类型检查、未使用变量、不可达代码、固定字段布局等优先作为 lint；其稳定名称解析和 source span 可继续供 LSP 的诊断、补全和跳转复用。语法高亮保持独立，不等待 LSP。
- **语法与词法完善：** 可选的 `super` 只是 `Base.method(receiver, arguments)` 的便利语法；更多字符串转义、其他字符串字面量形式和前向声明按实际需求添加，不阻塞运行时主线。
- **元方法查找优化（低优先级）：** 已知元方法名已经映射为紧凑 `MetaMethod` 枚举；每个 Object 和 Class 用一个 32 位位图缓存自身 field 表中不存在的元方法，写入对应字段时按位失效。实际定义仍以 `StringValue` 名称保存在现有 `std::unordered_map`，命中时仍会进行字符串哈希。只有 benchmark 证明命中查找成为热点后，才为实际定义元方法的 Class 建立按枚举排序的稀疏数组，以二分查找替代字符串哈希。该优化不改变字段表作为定义来源，也不得让未使用元方法的 Class 承担完整枚举数组。

### STL 空容器成本与自有 hash map

以下数据使用项目当前的 Visual Studio 2022 17.14.7、MSVC x64、C++17 构建参数实测。`sizeof` 只包含容器对象本身；堆分配字节数通过替换全局 `operator new` 统计，不包含宿主堆分配器自己的元数据和对齐损耗。这些数字不是 C++ 标准保证，升级 MSVC 或更换标准库后应重新测量。

| 容器 | `sizeof` | 默认构造时的堆分配 | 初始状态 |
| --- | ---: | ---: | --- |
| `std::vector<Value>` | 24 字节 | 0 次，0 字节 | `capacity == 0` |
| `ValueFields` | 64 字节 | 2 次，共 176 字节 | 8 buckets |
| Class method `std::unordered_map` | 64 字节 | 2 次，共 168 字节 | 8 buckets |

空 `vector` 只初始化起点、终点和容量终点三个指针，构造成本很低。当前 MSVC 的空 `unordered_map` 会立即建立 bucket 存储和内部链表哨兵，因此即使永远不插入元素也会进行两次堆分配。一个同时内嵌空 fields 和 methods map 的 Class，仅这两个容器就占用 128 字节对象内存、至少 344 字节外部堆内存和 4 次堆分配；Object 自身的空 fields 也承担同类成本。

未来可以项目自己的开放寻址 hash map 替换运行时长期保存的 `std::unordered_map`，优先覆盖 Class fields、Object fields 和 Class methods；这同样属于低优先级内存优化，不阻塞元方法协议实现。目标不是复刻 STL 接口，而是针对 VM 的固定需求提供紧凑容器：空表不分配堆内存，第一次插入才创建连续 bucket；删除使用 tombstone 或后移策略；fields 支持任意 `Value` key，同时为字符串查询提供 `std::string_view` 异构查找，避免为了查询创建临时 GC string；扩容时把 capacity 计入 GC 外部内存阈值；提供明确的 trace 遍历入口以标记 key、Value、Closure 和其他对象引用。当前代码不会跨表修改长期保存迭代器或元素指针，因此自有表不需要承诺 rehash 后的引用稳定性。

在自有 hash map 完成前，不通过组合出多种 `ClassObject` C++ 派生类型来减少空表开销；Class 可以在运行时增加静态字段、宿主 method 和元方法，保持单一且地址稳定的 `ClassObject` 更重要。若空容器内存先成为实际问题，可以把现有 fields 和 methods 临时改为惰性分配，但这只是过渡方案，最终仍由自有 hash map 统一解决空表、节点分配、缓存局部性和 GC 外部内存计量。
