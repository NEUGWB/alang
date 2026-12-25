# PvZ 迁移后的语言与嵌入实施计划

更新：2026-12-23。本文是后续实施计划，已完成项用 ✓ 或勾选框标记，其余尚未实现。近期工作按本文排序；[总体路线图](roadmap.md)继续记录长期方向，当前 API 以[嵌入指南](embedding.md)和源码为准。

这次迁移已经证明，现有闭包、对象、元方法、迭代器、多返回值和有栈 Thread 足以表达完整的任务调度与策略。下一阶段优先消除实际绕路、改善宿主生命周期，不重新设计对象模型，也不把游戏调度放进 VM。

## 优先级与实施顺序

P0 是长期运行宿主的正确性，P1 是直接改善书写及接入体验的能力，P2 是调试和库的补充，P3 暂缓。表中序号为建议实施顺序；每项先做最小闭环及回归测试，不等待同组所有功能一起完成。

| 顺序 | 优先级 | 工作 | 层次 | 规模 | 迁移中的依据 |
| ---: | --- | --- | --- | --- | --- |
| 1 | P0 | ✓ `CallResult` 使用独立 GC 指针数组保活 | Embed / GC 根 | 已完成 | 结果根与宿主持久根分离，不再逐值 release 临时结果 |
| 2 | P1 | ✓ `int.from` / `float.from` 显式数值转换 | 核心类型库 / Script | 已完成 | Int/Float 互转及 String 解析 |
| 3 | P1 | 参数尾逗号（括号内换行已完成） | Parser / Script | 小 | 长参数列表已可跨行，尾逗号暂缓 |
| 4 | P1 | ✓ 进制整数、科学计数法、常用字符串转义 | Token / Script | 已完成 | 十六/八/二进制、指数、控制字符及字节转义；Parser 直接读取 token 解码值 |
| 5 | P1 | `NativeCall` 参数与异常包装辅助 | Embed / 原生扩展 | 小到中 | 每个宿主都要重复整数范围、精确 Float、字符串等校验 |
| 6 | P1 | ✓ 普通 chunk 文件 import；宿主源码加载接口待做 | Loader / Script / Embed | 部分完成 | 已有相对路径、缓存、循环检测；资源包或内存来源尚未接入 |
| 7 | P2 | CFunction 名称、子 Thread 调试接入 | Debug / Embed | 中 | 调用栈只有 C 函数地址，主要逻辑运行在新建协程中 |
| 8 | P2 | ✓ `range`；`enumerate` 后续按需补 | 标准库 / Script | 小 | 大量手动计数、while 和加一代码 |
| 9 | P2 | 可选日志输出回调与加载来源提示 | Embed / 宿主工具 | 小到中 | GUI 不一定有控制台，脚本副本与实际加载文件容易混淆 |

强制 GC、错误展开、重复调用和 x86/x64 测试贯穿上述工作，不另排在全部功能之后。不以 Fibonacci 优化作为这些功能的前置条件；性能测试只针对新增机制的实际成本。

## 1. CallResult 的 GC 结果对象

### 已实现：只保存 GC 对象指针

原实现把调用结果逐个加入按对象身份去重的 `retained_host_values`，临时结果与宿主持久值共用根；释放其中一个结果可能解除其他持有者依赖的根。

现在 `CallResult` 自己保存返回值和 Error Value（无错误时为 `Value::null()`），通过只读的 `values()`、`error()` 访问。构造时统计其中的 GC 对象，独立的 `CallResultObject` 在同一块 GC 分配的尾部保存 `Object*` 数组，详细布局见[内存与 GC 分配方式](memory-management.md)：

```cpp
struct CallResultObject final : GCLinkedObject {
    std::size_t count;
    Object* objects[1];

    void trace(GarbageCollector& gc) override {
        for (std::size_t index = 0; index < count; ++index) {
            gc.mark(objects[index]);
        }
    }
};
```

完整 Value 不在 GC 容器内重复保存；Int、Float、Bool、Null 和内联短字符串不占指针数组的空间。后续每次 trace 直接 mark 指针，不再判断 ValueType。相同结果中的重复引用允许保留，GC 的标记位保证不会重复追踪对象。

这仍是内部 Object 子类，没有 Class、fields、methods 或新 ValueType。成功返回一个 Error 是普通返回值，不等同于执行失败；失败状态仍由 `succeeded()` / bool 转换表示。

根关系如下：

```text
GC linked 链表（root_count > 0 表示宿主结果仍存活）
    └── CallResultObject
            └── Object* 数组 → Object / Closure / String / Error / ...

VM 的宿主持久根集合
    └── 显式保存的宿主值
```

### 生命周期与异常安全

- `CallResult` 可移动构造、不可复制或赋值；移动构造转移同一条根，不复制根，移出对象变为空结果。
- 析构解除自己的结果根并立即释放 linked `CallResultObject`，不会逐个删除它引用的脚本对象，也不触发 GC。结果之间可以任意顺序销毁，不依赖临时根的 LIFO 顺序。
- `release(value)` / `release_all()` 只影响宿主持久根，不影响活动结果；结果析构也不会移除持久根。
- VM 必须晚于所有 CallResult 析构；Runtime 包装器可以提前析构。与其他 VM 操作一样，不允许并发从多个 OS 线程修改。
- 零返回值或完全由基本值组成的结果不分配 CallResultObject，也不登记根；返回一个 null 与零返回值仍有区别。
- `values()` 和 `error()` 只读，防止修改返回槽后与构造时的指针快照脱节。修改所引用对象的 fields 不受影响，其引用仍由该对象的 trace 跟踪。
- 先通过批量临时根直接保护原有的 Value 数组和 Error Value，再分配 GC 结果对象并填入指针；这覆盖元方法 helper 返回的仅在 C++ 局部保存、已不在 VM 栈上的 Value。
- 新 GC 结果对象登记到活动根集合之后，才清除 Thread 错误或恢复原来的栈顶。筛选、分配或登记失败时，临时根通过 RAII 退出；未登记的 GC 容器由后续 GC 回收，不留下活动根。
- 普通调用、成员调用、成员 get/set、算术/位运算/一元/比较、Thread run、迭代器 prepare/next 和错误分支已统一使用此机制；脚本内部调用帧与返回值搬运不变。

### 长期保存与迁移

裸 Value 的复制不会创建新根。需要让结果中的值在 CallResult 析构后继续存活，应在结果仍活着时提升为宿主持久值：

```cpp
alang::CallResult result = runtime.call(chunk);
alang::Value saved = runtime.root_value(result.values().at(0));
// result 可以析构；saved 用完后 runtime.release(saved)。
```

也可以写入其他可达对象的字段或 global。不要先销毁临时 CallResult，再尝试保存其中已经失去根的对象。

直接返回 Value 的 `compile`、`loadfile`、`create_object`、`member` 等接口仍保留原来的持久根契约；此实现不引入 per-Value Handle、shared_ptr 或引用计数。持久根仍按对象身份去重，不代表多个组件各自独立的所有权。

宿主源码需要把 `.values`、`.error`、`.succeeded` 改为相应只读访问器，并删除对每个临时调用结果的逐值 release。PvZ 的 Finish 后续可以据此简化；本次只修改 alang，未修改 pvztoolkit。

回归覆盖：同一对象的多个结果、持久根重叠、任意销毁顺序、移动构造和容器扩容、Runtime 先析构、异常展开、GC 分配前保护、标量/多返回值、闭包与循环引用、Error、Thread 和迭代器。

## 2–5. 高频书写与原生绑定

### 显式数值转换

沿用 `string.from` 风格，已实现 `int.from(value)` 和 `float.from(value)` 的 Int/Float 互转及 String 解析，不引入数字到 Bool 的隐式转换。String 转换直接调用 `std::stoll` / `std::stod`，既有 `string.to_number()` 仍保留。

Float 转 Int 直接使用 C++ `static_cast<int64_t>`，有效范围内向零截断；NaN、无穷和超出 int64 范围的值属于 C++ 未定义行为。大 Int 直接转换为 Int 保留原值，不经过 double；转 Float 可能损失精度。

### 换行、尾逗号、字面量

- [x] 函数实参、形参、分组表达式、条件和下标表达式的 `()` / `[]` 内允许换行；括号外在 `=`、二元运算符、逗号等仍需后续内容的位置也允许续行，完整表达式后的换行仍分隔语句。
- [x] 括号中嵌套 `fun(){ statements }` 时，函数体内部的换行仍然是语句分隔符。
- [ ] 实参/形参列表允许尾逗号；本次暂不实现。
- [x] `0x` / `0X` 十六进制、`0o` / `0O` 八进制、`0b` / `0B` 二进制整数和十进制科学计数法；各数字部分支持下划线分隔。token 层校验非法数字、分隔符位置和 int64/double 转换范围，并生成解码值。
- [x] 字符串 `\'`、`\"`、`\\`、`\0`、`\a`、`\b`、`\f`、`\n`、`\r`、`\t`、`\v` 与两位 `\xHH` 字节转义；同步行列诊断、VS Code 高亮和 Token/Parser/VM 测试。具体规则和完成表见[语法记录](grammar.md#6-字符串字面量)。Unicode 转义、多行/raw 字符串仍按需另做。
- [x] 测试多行调用、注释、嵌套函数体、REPL 未完成输入及原有语句分隔；尾逗号当前测试为拒绝。

### NativeCall 辅助

复用本次宿主中的重复逻辑：带上下界的 Int 读取、显式允许精确整数 Float 的读取、Number/字符串读取，以及可选参数和默认值。缺参与显式 null 的默认策略应明确，不能悄悄混淆；宿主特有的地址范围和内存类型表继续留在宿主中。

读取失败包含原生函数名、参数位置、预期类型/范围与实际类型。返回 `string_view` 等借用视图时说明根和有效期，必要时复制，不让新辅助接口引入悬空引用。

可提供显式选择的 C++ 异常转脚本 Error 包装器，但不全局改变 CFunction 异常传播规则。`HostContext` 类型安全捕获可以随后增加模板辅助；宿主引用不得比 VM 中相关 closure 更早失效，包装对象只 trace 自身含有的脚本值，不延长外部 C++ 对象寿命。

## 6. 模块加载

遵循[模块设计](module-design.md)：文件按普通 chunk 编译，`import(path)` 原样返回并缓存零个或多个值；需要具名导出时可显式返回普通 exports Object。不增加 ModuleObject、第二套编译模式或模块变量指令。

已交付相对导入、规范化身份、VM 内缓存、加载中检测、失败清理和循环导入报错；循环错误列出完整路径链，运行错误沿用现有调用栈。来源元数据直接使用已有 `CompiledUnit::source_name`。

仍需为宿主抽象解析和读取源码的接口：输入请求与导入者身份，返回稳定模块标识、用于诊断的来源名和源码；当前只从磁盘读取，后续可接资源包或内存。VM 缓存已参与 GC，不借用临时 `CallResult` 的存活期保活模块。

缓存的是模块的完整返回值序列，零返回值也表示成功加载；宿主相关的状态宜通过工厂参数显式创建，例如 `framework.create(host)`，避免同 VM 中第二个会话误用第一个 host。当前不做热重载或循环导入的半初始化 exports。

脚本侧 `import` 已复用可重入的 CFunction 内调用入口；宿主直接导入仍需完善独立 API，当前可用现有 `VM::loadfile` / `VM::call` 或调用 global `import`。

## 7–9. 调试、迭代工具与 GUI 接入

- CFunction 注册时保存可诊断名称，trace 优先显示 `pvz.ReadProcessMemory` 等名称，未命名时才回退到地址。明确函数别名只改变查找名还是诊断名。
- 增加新 Thread 的调试接入策略以及切换/选帧能力，不简单复制旧 Thread 中指向 Debugger 的裸上下文指针；保证调试器解绑和 VM 销毁后没有悬空 hook。
- `range` 已实现：支持 `range(stop)`、`range(start, stop[, step])`，包含 start、不包含 stop，支持负步长、拒绝零步长，使用现有 iterator 协议；同时修复并测试 `for` 循环变量逐轮关闭 upvalue，覆盖 continue/break、嵌套闭包、yield 和 GC。实现和测试均在 alang 内，不修改 pvztoolkit。具体见[标准库说明](standard-library.md#整数迭代器-range)。后续 `enumerate` 也作为库函数，不新增循环字节码或特殊语法。
- 日志可提供可选输出回调，默认仍用标准 C `FILE*`，不恢复 iostream。回调在脚本执行线程触发，GUI 更新由宿主排队；规定重入、异常和回调上下文寿命。
- 宿主加载日志记录实际文件路径，必要时记录会话或加载序号。脚本副本不同步不是语法问题，不为此增加自动热更新；修改后重新加载的行为保持显式。

## 暂缓项与边界

- P3：`yield` 接收恢复参数、CFunction continuation、`try/finally`、通用字符串表示元方法、`+=`、默认参数、`repeat/until` 等，依实际需求提升优先级。
- VM 不提供跨线程停止请求或指令预算；脚本死循环由脚本作者自行处理，宿主也不应从另一线程并发操作 VM。
- 不提供显式 `thread.close()`：协程不持有文件等外部资源。Ready/Suspended Thread 失去全部外部引用后由追踪式 GC 回收；可达的 open upvalue 会保留所属 Thread，整个不可达的引用环会一并回收。
- 本次不引入数字到 Bool 的隐式转换、数组字面量、独立构造函数语法、Python 式 Module、引用计数或 `shared_ptr`。
- Object 已有任意 Value key、对象字面量、下标、字段遍历；不因旧 TODO 仍写着 Map 就再做一个功能重复的容器。
- 元方法和手写 hash map 的性能优化、GC 容器容量记账仍以测量为依据，不挤占本次的正确性和嵌入可用性工作。
- 游戏操作、内存地址、任务分组、波次和时钟属于宿主或脚本库。迁移暴露的通用语言问题才进入 alang 核心。
