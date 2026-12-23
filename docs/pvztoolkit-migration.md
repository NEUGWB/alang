# pvztoolkit 从 Lua 迁移到 alang

本文记录 `D:\code\pvztoolkit-master` 自动挂机脚本的迁移方案与进度，更新于 2026-12-22。x86 已通过测试；已接入 Lua / alang 双后端、九个原生接口和 tick 回调，并在单个 `bin/script/pvz.al` 内实现 16 炮策略及其全部依赖。三个支持版本的完整 20 波、补救和修炮操作已经用模拟环境与原 Lua 对照。10 炮、24 炮和其余通用 Lua 工具尚未移植，未进行实机时序验证。

## 第一阶段落地情况

- 工具的“运行脚本”入口先选择 Lua / alang，再选 `.lua` / `.al` 文件；原有 Lua 文件和依赖保留，同一会话仅启用一个后端。
- 新增 `src/script_alang.h/.cpp`，用可替换的 `AlangHost` 隔离 VM 与实际游戏；`script_alang_host.cpp` 适配原有内存、窗口、操作队列、阵型和出怪接口。
- `Script::Run` 的加载请求、`Script::Tick` 和会话销毁在独立脚本线程串行处理；网络侧等待 tick 完成再发送操作，GUI 不同步等待脚本加载。
- `bin/script/pvz.al` 自包含 16 炮：内存视图、选卡、波次时间、炮序/冷却、核弹/樱桃补救、修炮、收集、血量检查及任务清理。生产入口只加载选中的 `.al` 文件一次，无 import 或前置框架依赖；`alang_demo.al` 同样自包含，只打印生命周期及等待结果。
- 支持原生操作地址完整的英文版 1001 / 2001 / 2002，其他版本明确拒绝。原有“战斗开始后游戏时钟不变即离战清理”的行为保持不变；没有改成保留任务的暂停。
- pvztoolkit 恢复 `build.bat` + NMAKE 构建，删除其 `build.ps1`；仅构建 alang 依赖时调用 alang 自己的 `build.ps1`。`build.bat` / `build.bat debug` 构建匹配 CRT 的 x86 库和工具，产物为 `out/pvztoolkit.exe` / `out/pvztoolkitd.exe`，中间文件按配置隔离。`build.bat test [debug]` 单独运行 mock 测试，`build.bat copy` 只同步资源和脚本。已有第三方 Debug 库仍有缺 PDB / CRT 默认库冲突警告，实际试用优先 Release。
- 使用方式、完整时序和离线测试范围位于 pvztoolkit 的 `docs/alang-scripting.md`。单文件 16 炮已完成离线验证，但不能把模拟环境通过当成实机挂机验收。

## 结论与范围

可以迁移。alang 已支持闭包、多返回值、变参、CFunction、Class/Object、动态字段、元方法以及可跨多层脚本调用暂停的 Thread，能够表达现有挂机框架。主要工作是宿主绑定、Lua 框架改写和游戏时序验证，预计不需要为迁移增加新的语法或字节码。

迁移范围包括 `src/script.h`、`src/script.cpp`、构建与脚本选择入口，以及 `bin/script` 下的四份 Lua 文件。游戏内存操作、阵型设置、GUI、server.dll 和通信协议继续复用现有实现。

采用并行验证的方式逐步替换：保留 Lua 入口以便对照，新脚本使用 `.al` 扩展名。同一次挂机会话只启用一种脚本后端，避免两套调度器同时向游戏发送操作。

## 当前结构

| 位置 | 职责 | 迁移工作 |
| --- | --- | --- |
| `src/script.h`、`src/script.cpp` | 创建 Lua VM、注册接口、加载脚本、更新游戏状态和调用回调 | 改为宿主拥有 VM，Runtime 借用 VM，并注册 CFunction |
| `src/client.cpp` | 接收 tick，调用 `Script::Tick` | 保留事件来源，明确 VM 执行线程 |
| `src/toolkit.cpp` | GUI 选择并启动 `.lua` 文件 | 增加 `.al` 过滤和后端选择 |
| `bin/script/pvz.lua`，约 39 KB | 内存对象、选卡、炮序、波次时间、协程调度框架 | 移植为 `pvz.al` |
| `bin/script/16pao.lua`、`10pao.lua`、`24pao.lua` | 具体挂机策略，合计约 13 KB | 16 炮已合入单个 `pvz.al`；10/24 炮待迁移 |
| `build.bat`、`makefile.debug`、`makefile.release` | x86 MSVC 构建和 Lua 链接 | 增加对应架构和运行库配置的 alang 静态库 |

当前 C++ 注册九个脚本接口：`SystemSleep`、`PostMessage`、`ReadProcessMemory`、`WriteProcessMemory`、`GetPixel`、`AddOp`、`Error`、`SetLineup`、`SetSpawn`。迁移初期保留这些名称和功能，重新实现参数读取、类型检查、返回值及错误报告。

`Script::Tick` 写入 `gameUI`、`gameClock`、`globalClock`、`refreshCd`、`hugeCd`、`wave`，然后按状态调用 `OnEnterSelectCardsStage`、`OnEnterFightState`、`OnLeaveFightState`、`TickGlobal`、`TickGame`。应保留回调顺序、重复 tick 过滤和游戏暂停时的处理规则。

## 构建与宿主集成

### x86 与运行库

pvztoolkit 使用 VS 2022 x86 工具链，Release 使用 `/MT`，Debug 使用 `/MTd`。alang 的 [build.ps1](../build.ps1) 已支持 `-Architecture x86` 和 `-RuntimeLibrary MT/MTd/MD/MDd`；默认仍使用 x64，不可把默认的 64 位库直接链接进这个宿主。

构建约定如下：

- 能生成 x86 Release `/MT`、x86 Debug `/MTd` 静态库及相应测试程序。
- 按架构、配置隔离输出目录，避免 x64/x86 或 Debug/Release 的 `.obj`、`.lib` 混用。
- 宿主、alang 及依赖库保持兼容的 MSVC ABI 和运行库配置，特别是 STL 调试配置。
- alang 自身通过 Developer PowerShell 导入工具链；pvztoolkit 在 BAT 内直接调用 `vcvarsall.bat x86` 和 NMAKE，不再嵌套 PowerShell/cmd 命令字符串。

x86 已运行 `Value`、VM、词法、语法、编译器、嵌入、CLI 测试，详情见 [32 位构建检查](x86-build.md)。宿主接入另有不连接游戏的 mock 测试。游戏地址沿用现有地址转换规则，并检查输入属于 uint32 范围，不把脚本的 64 位整数直接当成任意宽度的宿主指针。

直接在 pvztoolkit 中编译 alang 源码可以作为集成备选，但仍须处理相同的 ABI 和配置问题。优先使用静态库，便于单独测试和复用。

### VM、Runtime 与 CFunction

每个 alang 脚本会话由宿主拥有一个 `alang::VM`，并创建借用它的 `alang::Runtime`。先调用 `register_standard_library(machine)`，再创建承载原生接口的普通 `pvz` Object。相关接口见 [embed.h](../src/alang/embed.h) 和[嵌入文档](embedding.md)。

Runtime 的 `loadfile` 只编译并返回 chunk closure，`call` 才执行；加载与编译异常由宿主捕获，执行失败则读取 `CallResult::error_trace()`。GUI 宿主可以用标准 C `FILE*` 接入日志，不依赖控制台。

宿主从空闲 VM 发起调用时使用 Runtime；已经进入 CFunction 的代码使用当前 Thread 的栈和底层 VM API。`Runtime::call`、`run_thread` 等接口有空闲状态约束，不能在正在执行的脚本回调里直接重入这些高层入口。CFunction 的参数、变参和返回值约定见 [CFunction 扩展指南](cfunction-extension.md)。

### 执行线程与生命周期

当前 `Script::Run` 从 GUI 回调进入，而 `Script::Tick` 从连接线程进入。迁移时必须把加载、执行、字段更新、GC 和销毁串行化到同一个宿主执行线程。alang Thread 是 VM 协程，不提供多个操作系统线程并发访问 VM 的能力。

建议由一个执行循环处理脚本命令和 tick：GUI 只投递启动/停止调度请求，网络侧提交 tick，执行循环依次调用 VM。停止调度只在当前脚本调用返回后处理，不是跨线程中断 VM；脚本死循环由脚本作者自行处理。命令需要独立唤醒机制，不能等到游戏开始产生 tick 才处理加载请求。涉及 FLTK 的操作继续交给 GUI 线程，并避免 GUI 等待 VM、VM 又同步等待 GUI 的互相等待。

长期保存的 `pvz`、回调和任务必须对 GC 可达。Runtime 返回给宿主的 GC 对象会进入 VM 的宿主根集合；复制 `Value` 不增加根计数，销毁局部 `Value` 或 Runtime 也不会自动解除这些根。初始化 closure、临时结果和已记录的 Error 用完后应按生命周期 `release`，避免反复加载或每 tick 调用使根集合持续增长。`release_all` 会清除整个 VM 的宿主根，只能在确认没有仍需保留的宿主值时使用。

暂停的任务由调度器持有，任务结束或离开战斗后撤销引用。停止/重载时先停调度、处理或丢弃本会话尚未发送的操作，再在执行线程清理会话。第一版可以每次重新加载创建新 VM，简化旧任务、回调和状态的隔离。

## 文件加载与公开接口

沿用[普通 chunk 返回对象](module-design.md)的设计，不以实现 `require`、`import` 或专用 ModuleObject 为前提。当前按用户要求采用单文件，加载顺序为：

1. C++ 创建普通 `pvz` Object，写入原生接口、版本、DPI 和地址表。
2. 加载用户所选 `.al` 文件一次，把该对象作为 chunk 的第一个实参传入；运行 16 炮直接选择 `pvz.al`。
3. 该文件同时定义需要的辅助函数和策略，在对象上安装生命周期回调。
4. 宿主检查执行是否成功，继续持有原来的 `pvz`；不要求脚本返回对象，返回同一对象也不会撤销其持久根。
5. 宿主驱动生命周期回调。选卡协程调用 `NewLevel` 配置卡片和波次任务。

测试用 C++ 入口仍可选传前置辅助文件，第二个 chunk 参数 `frameworkOnly == true` 时 `pvz.al` 只安装辅助函数、不启用 16 炮。GUI 不使用这个前置加载模式。以后有模块机制再考虑拆分，目前运行策略只需要一个文件。

以下片段只展示加载约定，不是完整框架：

```alang
# pvz.al
var pvz = ...

pvz.Delay = fun(duration) {
    var start = pvz.gameClock
    while (pvz.gameClock - start < duration) {
        yield
    }
}

return pvz
```

```alang
# 同一个 pvz.al 内继续定义策略，不是第二个文件
pvz.NewLevel = fun() {
    # 配置本轮选卡和定时任务
}
```

生命周期函数放到 `pvz.OnEnterFightState`、`pvz.TickGame` 等 fields 中，宿主通过 `Runtime::call_member` 调用。普通 Object 的函数字段不自动接收 `self`；只有 class methods 使用显式第一个参数接收对象。初期保留原来的接口拼写，避免迁移同时引入大范围重命名。

Lua 中直接写入 global 的植物、僵尸常量改为 `pvz` 的字段或子对象，脚本内用 local 别名引用。alang 的 chunk 顶层声明不会自动成为 global，也不允许未声明赋值创建 global。

alang 脚本使用选定路径，不依赖当前工作目录；Lua 的模块搜索路径包含 EXE 所在目录。源文件使用 UTF-8；16 炮所需中文植物别名已通过选卡及补救测试。Windows 文件选择器仍沿用 ANSI 接口，完整 Unicode 文件名支持留待后续。

## Lua 语义与数据结构改写

| Lua 写法或能力 | alang 迁移方式 |
| --- | --- |
| `local`、`function`、`nil` | `var`、`fun`、`null`；控制流使用规定的括号和大括号 |
| `not`、`~=`、字符串 `..` | `!`、`!=`、`string.concat` |
| `x or default`、`cond and a or b` | 显式条件；alang 的 `and/or` 返回 Bool，不传播操作数 |
| 数字作为条件 | 改为比较表达式；alang 不允许数字隐式转 Bool |
| 字符串作为条件 | 核对空串：Lua 中为真，alang 中为假 |
| numeric `for`、`repeat ... until` | 使用 `while`；后者保证至少执行一次后再判断退出 |
| `#values`、`table.insert` | Array 的 `size()`、`push()` |
| `ipairs`、`pairs` | 顺序集合使用 Array；需要索引时显式维护，不能假设 Array 迭代自动返回 Lua 的 index/value |
| `table.unpack` | 少量固定字段显式读取；动态数组展开需另行封装，不把 `...` 当作通用 Array 展开 |
| Lua 迭代器返回 `nil` 表示结束 | alang 迭代器用零返回值结束；`return null` 仍是一项有效结果 |
| `setmetatable`、`__index`、`__newindex` | Class 或对象 fields 上的 `__get`、`__set` |
| `__add` | 使用已有 `__add` 元方法实现结构地址按元素偏移 |
| `obj:Run(f)` | 定义 method 后写 `obj.Run(f)`，method 的第一个形参显式接收对象 |
| `debug.traceback` | 使用 Error 保存的调用栈；宿主读取 `error_trace()`，脚本读取 Error 的 `trace()` |

### 数组、字段与索引

内部顺序集合改成 0 基 Array；游戏行列、波号、植物和僵尸类型 ID 保持原本含义，只在真正的集合索引边界转换。波次表可以预分配 21 格，让 1～20 直接对应波号，明确第 0 格不用；这不改变 Array 的 0 基规则。

Lua table 兼有数组和字典功能，不能全部机械改成 Array。建议：

- 卡片、炮序、待执行任务使用 Array。
- 名称、类型 ID、元数据查询使用支持 Value key 的普通 Object。
- `TaskList` 使用任务记录数组，例如包含 `tag`、`worker` 的对象；任务规模小时显式扫描 tag，并保持稳定的启动次序。
- 清理任务时使用显式删除或延后统一清理，不照搬 `table[key] = nil` 的删键语义。

把 Lua numeric `for` 改成 `while` 时要检查闭包捕获。例如每波创建回调，应在循环体内声明当前波号的局部副本，避免所有回调共享不断更新的循环变量。

### 内存对象

Seed、Plant、Zombie 等包装对象保存地址与元数据，用 `__get` 读取游戏内存，用 `__set` 写入，用 `__add` 按结构大小构造新包装对象。元数据本身作为普通字段保存，避免读取元数据时再次递归触发同一个元方法。

alang 先查普通 field/method，再查 `__get/__set`；应避免缓存同名游戏属性，以免后续读写绕过元方法。宿主需要原始字段访问时使用 `member/assign`，需要语言级分派时使用 `get_member/set_member`。

这些元方法只负责同步内存访问，不在其中等待游戏 tick 或 yield。活植物、活僵尸枚举可以返回普通迭代器 closure，结束时使用零返回值。

## Tick、协程与错误处理

保留现有的游戏 tick 驱动模型：更新时钟和波次信息后，恢复相应的脚本 Thread。`Delay`、`UntilGameClock`、`UntilWaveTime` 和 `WaitUntil` 都在条件未满足时执行 `yield`，下一次恢复后重新判断。

alang 支持从普通脚本函数的多层调用中 yield，因此 `任务 → 发炮逻辑 → Delay` 不需要改成回调状态机。`thread.create` 对应创建任务，`run` 对应启动/恢复，`state` 区分 ready、running、suspended、dead。当前暂停后的恢复不接受参数，现有 Lua 调度代码也没有依赖恢复值，暂不需要扩展 yield 表达式。

`pvz.NewTask` 返回可重复调用的启动函数；每次调用都创建并立即运行新协程。新框架在首次执行之前登记记录，保证嵌套启动也能检查 tag 重复，结束的任务在后续 tick 清理。不能把启动函数变成只创建一次、完成后仍重复恢复的 Thread。

脚本侧 `worker.run()` 运行 worker 失败时，错误留在 worker 内部，调用方得到零返回值；仅看 dead 状态无法区别正常完成和失败，外层 `call` 也不能自动取得这个 worker 错误。

`worker.error()` 现已实现，返回 Error 或 null。最小框架在 run 后检查并用 `error.raise(failure)` 再次抛出同一错误，保留原始调用栈，宿主停掉整个脚本会话的后续 tick。备选仍可以由 C++ 调度，使用 `Runtime::run_thread` 获取 `CallResult`；这要求从空闲 VM 发起调用，不能从正在运行的 CFunction 中重入 Runtime。

框架按登记次序遍历任务快照，用 `lastTick` 保证首次立即执行后的任务不在同 tick 再次恢复。`ClearTasks` 只增加战斗队列的代次，使快照中的旧战斗任务也失效；它不会抢占当前正在执行的函数，不清理 global 任务。相同截止时间的任务保持稳定顺序，不依赖 Lua `pairs` 的未指定顺序。

生命周期按原 Lua 分开：进入选卡只更新场景并替换独立的选卡协程；入战重新创建收集/修炮/血量检查；离战清空波次表和战斗任务，保留选卡协程及 global 任务。炮位、轮转、最近发炮记录、核弹交替计数跨轮次保留，首次布阵后不重复布阵。同 tick 的选卡/离战不会误删新选卡协程；宿主原有的游戏时钟不变离战判断不变。离线测试已覆盖同会话连续三轮、未完成任务取消及与 Lua 的轨迹对照。

## 游戏时序约束

参考 [pvz.tools 游戏知识](https://pvz.tools/wiki/)和[脚本说明](https://pvz.tools/scripts/)，时间通常使用 cs，即正常速度下的 10 ms。精确等待应以游戏内部时钟为准；系统 sleep 只适合已有的宿主等待用途，不替代 `Delay` 或波次调度。

迁移和实机验证重点包括：

- 暂停时 gameClock 不推进，游戏任务不能按墙钟时间提前执行；选卡阶段仍需正确处理 global tick。
- 一轮 20 波，第 10、20 波为大波，第 9、19 波末尾和第 20 波的刷新判断有专门逻辑。
- 波次零点和负时间调度依赖 `refreshCd`、`hugeCd`、wave 及现有计算，不用固定墙钟间隔替代。
- 保留炮序、炮冷却、发射到生效的提前量，以及现有防止“粘手”的点击时序。
- 选卡、入战、离战、重新开局和异常退出都要清理对应任务，防止旧会话继续发出操作。

网站用于理解机制；具体内存偏移、版本差异和操作参数仍以现有工具代码及目标游戏版本的实测为准。

## 实施阶段与验收

| 阶段 | 交付内容 | 验收标准 |
| --- | --- | --- |
| 1. x86 与最小嵌入 | alang x86 静态库、工具中的独立 alang 入口、最小 CFunction 和 `.al` 文件 | x86 测试通过；无游戏时也能验证宿主调用脚本、脚本调用宿主、多返回值和 GC |
| 2. Tick 与协程 | 生命周期回调、游戏时钟字段、Delay/Until、TaskList、At/Now/After、worker 错误查询 | 注入模拟 tick，验证跨多层调用暂停、恢复、终止、重复任务和错误调用栈 |
| 3. 内存对象 | 九个原生接口、Seed/Plant/Zombie 包装和活对象迭代器 | 用模拟内存验证地址计算、读取、写入、类型转换、空集合和迭代结束 |
| 4. 完整框架 | 选卡、炮序、自动修炮、出怪信息和状态清理 | 已完成 16 炮需要的子集；其余功能随策略需求移植 |
| 5. 战术与实机 | 单文件 `pvz.al` 内的 16 炮 → 10 炮 → 24 炮 | 16 炮离线对照已通过；实机仍需核对选卡、波次、炮序、操作时间以及多轮运行 |
| 6. 默认切换 | 默认使用 alang，更新构建、文件选择和使用说明 | 迁移脚本通过验收后，再移除不再需要的 Lua 绑定和依赖 |

离线测试用模拟 `AddOp` 记录操作及参数，回放 tick、内存读值和像素输入，核对预期的游戏时钟与操作顺序。Lua 和 alang 对照必须各自重放同一组输入，避免让两套后端同时控制游戏。测试源码放在独立 `.al` 文件中，沿用项目现有测试组织方式。

完整验证还应覆盖持续创建/结束任务、反复加载、强制 GC、离战清理、worker 错误，以及 GUI 启停与 tick 同时到达的情况。离线通过不等于实机时序已经验证；实机阶段记录每 tick 的脚本耗时和偶发停顿，确认脚本执行及 GC 不拖延操作。此迁移不以 Fibonacci benchmark 为验收依据。

当前已完成阶段 1、阶段 2、阶段 3 的原生绑定和 16 炮所需内存视图，以及阶段 4/5 的单文件 16 炮离线闭环。`At/Now/After`、波次负时间、大波偏移、轮转发炮、缺炮补救和后台维护均已实现。`tests/test_pvz16.cpp` 用同一模拟内存和 tick 模型运行 alang 与原 Lua，比较三个支持版本的完整 20 波轨迹，另覆盖修炮、补救及生命周期/错误/GC。后台尾递归改成循环，不依赖 alang 尾调用优化。

## 对 alang 本身的预期改动

- 已完成：构建脚本支持 x86 及与宿主一致的运行库配置，并提供相应测试。
- 已完成：提供 worker 保存的 Error 的读取入口。
- 其余内容优先在 pvztoolkit 的绑定层和 `.al` 框架实现，不预先增加 Lua table 兼容层、模块编译模式或专用 PvZ 字节码。
- Array 展开、协程恢复参数等便利功能，只有迁移中出现明确需求时再单独评估；Object 字段枚举已有宿主入口，可按需使用。

下一项是 16 炮实机多轮时序验收，再考虑 10/24 炮及其额外依赖。现有 Lua 后端继续作为可用入口和时序对照，不在完整验证前移除。
