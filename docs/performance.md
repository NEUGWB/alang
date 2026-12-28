# alang 性能优化记录与计划

本文记录已经落地的性能优化、可复现的阶段性基准数据，以及后续优化的优先级。它是性能工作的事实记录；语言功能的整体优先级仍以 [`roadmap.md`](roadmap.md) 为准。

## 优化原则

- 先测量再改动。以 Release 构建的多次运行中位数为主要判断依据，不根据一次运行决定取舍。
- 保持语言语义。优化不能损失 `int64` 精度、动态元方法、闭包、变参和多返回值等现有行为。
- 区分可信边界。Compiler 生成的内部字节码可以省略重复防御；CFunction、嵌入 API 和其他宿主输入仍必须检查。
- 同时检查速度、内存和字节码规模，不能只为一个递归 benchmark 改变通用设计。
- 每项优化至少运行 `test-vm` 和 `test-compiler`；涉及对象、GC、线程、CLI 或嵌入接口时运行对应测试或 `all-tests`。

## 基准约定

当前连续使用的微基准是 `benchmarks/benchmark_fibonacci.cpp`：编译递归 `fib(31)`，验证结果为 `1346269`，并只测量 `vm.call()`。构建与运行方式为：

```powershell
.\build.ps1 -Target benchmark-fibonacci
.\build\benchmark_fibonacci.exe
```

构建脚本使用 MSVC x64 Release 参数。以下数字来自同一轮优化期间的本机测试；绝对耗时会随 CPU、系统负载、编译器版本和温度变化，跨环境时只比较各自的相对变化。

| 阶段 | 样本 | 中位数 | 均值 | 范围 | 相对上一阶段 |
| --- | ---: | ---: | ---: | ---: | ---: |
| eval 类型检查外移和 opcode 模板化之前 | 5 | 264.894 ms | 约 265.57 ms | 未记录 | 基线 |
| 仅算术 eval 模板化 | 15 | 245.962 ms | 约 247.06 ms | 未记录 | 约快 7.1% |
| 算术、位运算、单目、比较 eval 全部模板化 | 15 | 230.540 ms | 230.665 ms | 225.792–235.757 ms | 约快 6.3% |

最终阶段另有一次复测为 `230.995 ms`；相对最初基线，中位数约改善 13.0%。Fibonacci 的热路径覆盖函数调用、整数加减和 `<=` 比较，但不单独覆盖位运算与单目运算，因此后两类改动目前只能由回归测试证明正确，不能把整段性能提升都归因于它们。

曾实验为零／一个接收者增加 `CallValue0/1` 和 `CallMember0/1`，并为零／一个返回值增加 `Return0/1`。纯调用手写字节码中，`CallValue1` 相对 `CallValue + AdjustResults(1)` 约快 `0.8%`；手写 `fib(31)` 的组合快路径约快 `1.75%`，但 `Return0/1` 单独没有测出稳定收益。这些收益只在几乎全由调用分派构成的微基准中可见，却要求 `FrameInfo` 保存额外结果模式，并增加 opcode、分派 case 和编译分支。项目最终撤销了这组快路径，统一使用 `CallValue`/`CallMember` + `AdjustResults` 与 `ReturnValue`。

该 benchmark 很适合观察解释器分派、调用和整数运算，但覆盖面很窄。今后的性能结论需要逐步加入更多工作负载，避免只针对 Fibonacci 过拟合。

`benchmarks/benchmark_workloads.al` 提供五项独立工作负载：整数循环与分支、普通函数调用、闭包 upvalue、对象方法与动态字段、数组 `push/get`。每项先预热一次，再计时五次，校验固定返回值并输出中位数、最小值和最大值。构建并运行 Release 版解释器：

```powershell
.\build.ps1 -Target alang-release
.\build\alang_release.exe .\benchmarks\benchmark_workloads.al
```

这组基准衡量的是脚本整体执行，不是单条 opcode 的隔离成本。需要比较改动时，请固定脚本、构建参数和机器环境，并重复运行整个进程；不同工作负载之间的绝对耗时不应直接当作单项操作的性能比值。

### Lua 5.5.1 对照（2026-12-26）

对照脚本为 `benchmarks/benchmark_workloads.lua`，使用 `D:\code\lua-5.5.1\build-msvc\lua.exe` 运行。两边均预热一次、计时五次，每项的返回值相同；下表取连续三个进程各自中位数的中位数，单位为毫秒。alang 使用 `/O2 /DNDEBUG` 构建的 `alang_release.exe`。

| 工作负载 | alang | Lua 5.5.1 | alang / Lua |
| --- | ---: | ---: | ---: |
| 整数循环与分支 | 127.2 | 21 | 约 6.1× |
| 普通函数调用 | 78.2 | 19 | 约 4.1× |
| 闭包 upvalue | 78.0 | 18 | 约 4.3× |
| 对象方法与字段 | 87.2 | 16 | 约 5.5× |
| 数组追加与读取 | 78.8 | 23 | 约 3.4× |

复现命令：

```powershell
& 'D:\code\lua-5.5.1\build-msvc\lua.exe' .\benchmarks\benchmark_workloads.lua
.\build\alang_release.exe .\benchmarks\benchmark_workloads.al
```

`benchmark_workloads.al` 直接由 Release 版解释器运行，不再使用单独的 C++ 工作负载基准。它使用 `time.now()` 测墙钟时间；Lua 脚本使用 `os.clock()` 测 CPU 时间。默认的 `build/alang.exe` 仍是未优化的 Debug 构建，不能用它复现上表。

这只是当前本机二进制的工作负载对照，不是解释器单项操作的严格归因。Lua 用 `os.clock()` 计 CPU 时间，在这里精度约为 1 ms；alang 用基于系统时钟的 `time.now()` 计墙钟时间。Lua 的对象测试使用 table/metatable，数组测试用 `table.insert` 和 1 基下标直接读取；alang 对应的是 Class/Object 和 `array.push/get`，两者语义相近但执行路径不同。Lua 可执行文件的具体编译参数未核实，因此不要把比值当作跨构建配置的结论。

### 手写整数循环快路径实验（`perf/integer-loop-fast-path`）

`benchmark_integer_loop.cpp` 直接构造 `CompiledUnitBuilder`，不经过 Parser/Compiler。基线逐条复制当前编译器为 `integer_loop` 生成的 22 条指令；其他版本只替换运算和条件测试指令，均计算 200 万轮并校验结果 `-1000000`。每个版本独立持有 VM，先预热一次，随后交错计时 9 次。下表为同一台机器连续三个进程的中位数之中位数，使用 MSVC x64 `/O2 /DNDEBUG`，只测 `vm.call()` 的墙钟时间。三种改动都单独对照同一基线测试；整数寄存器版本只替换累计和的 `Add`/`Sub`，递增 `i` 仍走原指令。

| 字节码版本 | 静态指令 | 中位数 | 相对基线 |
| --- | ---: | ---: | ---: |
| 编译器等价基线 | 22 | 128.559 ms | — |
| 仅立即数 `AddI`/`ModI` | 20 | 80.792 ms | 快约 37.2% |
| 仅直接分支 `TestEqInt`/`TestLtIntK` | 18 | 77.819 ms | 快约 39.5% |
| 仅整数寄存器 `AddInt`/`SubInt` | 22 | 117.444 ms | 快约 8.6% |
| 立即数与直接分支叠加 | 16 | 30.636 ms | 快约 76.2% |
| 再叠加整数寄存器加减 | 16 | 26.749 ms | 快约 79.2%（约 4.8×） |

复现：

```powershell
.\build.ps1 -Target benchmark-integer-loop
.\build\benchmark_integer_loop.exe
```

上述数据来自手写字节码，是前端接入前的基准，不能直接视为普通 `.al` 脚本的提速幅度。现在编译器对右侧 `0..255` 的整数字面量，在全部二元算数、比较和位运算中设置 K 位，把 C 编码为立即数；其他值仍使用寄存器。`if`、`elseif`、`while` 中的比较使用 `TestCompare + Jump` 直接分支，复合条件中的 `and`、`or`、`!` 保持短路语义；需要布尔值的普通表达式仍生成比较结果。非整数操作数继续回退到原有浮点、错误检查和元方法路径。旧的 `AddI`、`ModI`、`TestEqInt`、`TestLtIntK` 指令保留供手写字节码与基准使用。两个单项优化的收益不能相加：它们都缩短同一热循环，叠加后还改变了分支与中间布尔值的执行路径。此实验说明整数循环还有明显的字节码设计空间，不代表所有工作负载都有相同收益。

2026-12-28 用 `benchmarks/benchmark_workloads.al` 复测了实际前端效果：由未修改的 `0c5c4a8` 编译器与当前编译器分别生成 `.alc`，两份字节码均交给当前 MSVC x64 Release VM 执行，以排除 VM 二进制差异。每项每进程预热一次、计时五次，下表是三个进程各自中位数的中位数，单位为毫秒。数据是立即数与直接条件测试**叠加**的收益，未单独隔离两者。

| 工作负载 | 旧前端字节码 | 新前端字节码 | 改善 |
| --- | ---: | ---: | ---: |
| 整数循环 | 135.503 | 71.465 | 47.3% |
| 函数调用 | 81.463 | 68.909 | 15.4% |
| 闭包 upvalue | 80.119 | 59.236 | 26.1% |
| 对象方法 | 89.119 | 81.743 | 8.3% |
| 数组 push/get | 80.643 | 67.567 | 16.2% |

`AddInt`/`SubInt` 的约 8.6% 单项收益仅作性能潜力参考，不列为当前前端优化目标。alang 的变量类型可在运行时变化，现阶段编译器无法证明一般的 `a + b` / `a - b` 两个操作数始终为整数，因此不能直接生成**不带类型检查**的整数专用运算。实验中的指令本身仍检查类型，非整数时回退通用路径；若将来考虑让编译器生成这种带守卫的指令，应另测混合类型工作负载的收益与代价，或先引入可靠的类型推断／运行时特化。

## 已完成的优化

### 编译期槽位与代码生成

- scope 结束后复用已经离开作用域且未被占用的 local 槽，物理槽数不再随顺序块的源码长度单调增长。
- 表达式通过 checkpoint 回收临时寄存器，减少深层和连续表达式的栈需求。
- 在目标槽已知时直传表达式结果，减少无意义的中间槽和 `Move`。
- 一个函数内部合并相同常量，包括字符串常量，避免重复常量项和重复字符串对象。
- 删除独立 `ToBool` 指令，由条件测试指令直接执行 truthiness 判断。
- 按捕获情况生成 `CloseUpvalues`，没有被捕获的 scope 不产生关闭指令。

相关提交：`1292f6c`、`33dc733`。

### 字节码与代码生命周期

- 每个函数持有自己的字节码，跳转地址只在函数内部解释，代码总池或大型 chunk 不再挤占跳转范围。
- `CompiledUnit` 独立保存一次编译产生的函数、常量和源信息，并由 closure 等实际持有者的 GC 可达性决定生命周期；反复 `loadstring` 不再要求永久追加到 VM 全局代码池。
- 编译期 `CompiledUnitBuilder` 使用可增长容器；完成后打包成单次 GC 分配的 `CompiledUnit`。运行期函数／类原型、字节码、行号、调试信息和名称使用裸指针与长度，长字符串常量留在单元内的字节池，仅在逃逸为脚本 `Value` 时生成 GC 字符串。
- 条件测试和长 `Jump` 配对；分支成立时直接取得相邻跳转目标，避免再执行一次完整 opcode 分派。
- 扩展 opcode 和跳转布局，为较长函数保留足够的分支范围。

相关提交：`525c2c9`、`84b03c0`。

### 调用、返回与 upvalue

- 普通参数、变参和多返回值统一保存在 VM Value 栈；调用帧只保存变参区间元数据，不为每层调用创建 `std::vector<Value>`。
- 调用统一保留实际结果，再由 `AdjustResults` 按接收者数量截断或补 `null`；返回统一使用 `ReturnValue`。`FrameInfo` 不保存接收数量。
- 曾尝试 `CallValue1To`、零／一结果调用及返回快路径；微基准收益不足以抵消 opcode、分派 case 和帧状态的复杂度，因此均已删除。展开 `...` 的调用仍保留独立 Vararg opcode。
- 普通返回只在实际执行 `CloseUpvalues` 指令时关闭 upvalue。唯一例外是运行时错误展开：控制流无法继续执行原字节码，因此 VM 必须主动关闭将要销毁的 frame 所持有的 open upvalue。
- method receiver 使用预留参数槽直接传入，避免每次调用为插入 receiver 而整体移动参数。

相关提交：`33dc733`、`96c7ae0`。

### 栈存储

- VM 使用自管连续栈，将已分配 capacity 与逻辑 top 分离。
- Compiler 为函数记录最大 `stack_size`，函数入口一次保证容量；执行期间的常规槽访问不再反复扩容。
- 退出 frame 时只移动 top，不逐个构造、写 `null` 或析构 `Value`；物理内存只在 GC 等合适时机按条件收缩。
- 内部可信路径提供不重复检查的访问方式，宿主可调用接口仍验证 `index < top` 并报告错误。

相关提交：`3815e14`。

### VM 热路径

- VM 假定 Compiler 生成的字节码合法，移除了 opcode 循环内对寄存器边界、未知值和不可能格式的重复检查。
- 算术、位运算、单目和比较的类型分派移到动态入口；进入 `_arith_eval` 等内部 helper 后，参数已经满足该操作的前置条件。
- 对每个 opcode 实例化整数运算和浮点运算模板，消除 helper 内部按 opcode 再做一次 `switch`；只调用一次的 lambda 已展开。宿主动态 API 仍保留运行时分派。
- 整数路径始终读取和计算 `int64_t`，只有至少一个操作数为 Float 时才进入浮点路径，避免为了提速丢失大整数精度。
- `LoadInt A,Bx` 直接生成 `0..65535` 的整数，不占用常量池；Stack 的 VM 内部路径直接写入整数 payload 和类型，避免创建临时 `Value`。它是缩小函数常量池的空间优化，不是执行速度优化。算术、比较和位运算继续使用统一的寄存器操作数指令，不为小整数维护独立快速 opcode。

整数立即数实验最初还加入了 `SubInt` 和 `LeInt`，以干净的 `98362f2` 为对照曾测得 `fib(31)` 中位数改善约 `3.81%`。后续手写字节码排除编译器和字节码布局差异后，`LoadInt + SubInt + LeInt` 相对 `LoadConst + Sub + Le` 的稳定改善只有 `1.74%–2.70%`。这组收益不足以支持把快速路径扩展到整套算术、比较和位运算，最终连 `SubInt`/`LeInt` 也一并删除，以保持指令集和 VM 分派简单。

`benchmark_fibonacci_immediates.cpp` 现在只隔离 `LoadInt`：两版的运算均使用 `Sub`/`Le`，指令数量和控制流完全相同，区别仅为小整数来自指令 Bx 还是常量池。预热栈和调用帧后交错运行 `fib(31)` 各 15 次，4 个进程中 `LoadInt` 版稳定慢 `11.75%–12.93%`；各进程中位数汇总后，`LoadConst` 约 `167.664 ms`，`LoadInt` 约 `187.983 ms`，退化约 `12.12%`。`LoadConst` 可以直接复制预构造的 16 字节 `Value`，而 `LoadInt` 需要分别写入 8 字节 payload 和 type；尝试改为普通临时 `Value` 或完整 16 字节写入后，退化扩大到约 `17%`，因此保留当前专用写入实现。

尽管极端热循环中 `LoadInt` 较慢，它能确定地减少小整数常量项及其 16 字节存储，并简化常量池内容，因此予以保留。Compiler 不再因为下一条是运算而融合加载；若运行速度比常量池大小更重要，未来应通过真实工作负载重新决定小整数采用 `LoadInt` 还是 `LoadConst`，而不是重新引入大量运算快速指令。基准可通过以下命令复现：

```powershell
.\build.ps1 -Target benchmark-fibonacci-immediates
.\build\benchmark_fibonacci_immediates.exe
```

### Value payload 读写

`benchmark_value_payload.cpp` 对比了两个同为 16 字节的值结构：一个使用 15 字节字符数组配合固定 8 字节 `std::memcpy` 读写 `int64_t`，另一个使用 `int64_t` 成员直接赋值。MSVC x64 Release 下以 7 个进程、每进程交错运行 15 轮测得，各进程中直接成员相对 `memcpy` 的差异为 `-0.87%` 到 `+2.10%`；各进程中位数再次取中位数后，`memcpy` 为 `10.240 ms`，直接成员访问为 `10.211 ms`，直接成员只快约 `0.28%`。单独复跑一进程时也曾测得直接成员慢 `0.86%`，说明该量级只是噪声。反汇编中没有 `memcpy` 调用或 `rep movs`，固定 8 字节复制已经被内联为普通 load/store。

因此保留 `Value::read_payload`/`write_payload`：当前数据没有证明直接成员访问更快，而 `memcpy` 不要求 payload 自身满足 `int64_t`/`double`/指针的对齐、严格别名和对象生命周期条件。`write_payload` 不再预先清零整个 payload，`read_payload` 也不再零初始化局部结果；无效字节没有语义，所有读取、哈希和常量合并都只能访问当前类型对应的有效字节。基准可通过以下命令复现：

以上结论只适用于当前的 Windows x64 目标。在严格要求自然对齐的平台上，`char payload[15]` 的类型对齐只有 1 字节，编译器必须让 `memcpy` 对潜在未对齐地址保持正确，可能把 8 字节复制拆成多个较小的 load/store；真正的 `int64_t` 成员则能从类型上保证 8 字节对齐，因而可能明显更快。不能通过把现有字符数组强制转换为 `int64_t*` 后解引用来获得这条快路径，因为这同时违反对齐、严格别名或对象生命周期要求。将来移植到严格对齐平台时，应在目标 CPU 上复跑本基准；若差异显著，再把 `Value` 改为含有真实整数成员且仍能维持 16 字节大小的对齐布局。

```powershell
.\build.ps1 -Target benchmark-value-payload
.\build\benchmark_value_payload.exe
```

相关提交：`4790de8`、`f4090c2`。后者对应上表最近一轮约 13.0% 的累计中位数改善。

## 后续优化计划

以下 P0–P3 只表示性能工作的内部顺序，不替代项目路线图的功能优先级。

### P0：建立可靠测量

1. 让 benchmark 记录 CPU、编译器版本、Release 参数和提交号，增加 warm-up，并统一输出样本数、中位数和分位数。
2. 将基准拆成若干独立热点：递归调用、整数／浮点算术、比较与分支、普通函数／method／元方法、closure/upvalue、Array、分配与 GC。
3. 增加接近真实脚本的组合 benchmark，并记录峰值栈、GC 次数、分配字节和字节码条数。
4. 保存优化前后的同机数据；若噪声与收益相近，则视为没有证据，不提交复杂化实现。

### P1：低风险热路径

1. 继续分析调用与返回 profile，重点评估减少 frame 初始化；不再为零／一结果重新引入调用帧状态，除非多工作负载数据证明有明显收益。
2. 增加安全的常量折叠，优先处理无副作用的数值表达式。
3. 在证明右值不会读取新声明时，省略“先写 `null`、再赋值”的第一次写入；必须保留 `var x = x`、同一多变量声明的互相引用和命名函数递归语义。
4. 对没有捕获或可以证明不逃逸的 closure，评估省略 closure/close 相关工作的收益和分析成本。

结果快路径的历史数据保留在上文作为负结果：窄微基准中的小幅收益不足以支持扩大 `FrameInfo` 和 VM 分派面。

### P2：分派与对象访问

1. 为 member、method 和元方法查找增加调用点缓存，并正确处理 Class 继承链和运行时字段覆盖导致的失效。
2. 当 profile 证明字符串哈希是热点后，把已知元方法名映射为紧凑枚举；只给实际定义元方法的 Class 建立稀疏槽，避免所有类型承担完整占位数组。
3. 已实现开放寻址 `ValueMap`，替换 Class/Object fields、methods 和 globals；空表不分配，支持任意 `Value` key、`string_view` 异构查找，bucket 容量纳入 GC。后续以 benchmark 评估负载因子和探测策略。
4. 研究函数调用 fast path，包括字节码 closure、CFunction 和带 `__call` 对象的分层入口；不能破坏动态替换 method 或元方法的行为。

### P2：内存与 GC

1. 统计 String、Array 和未来 Map 的外部 buffer capacity，把它们纳入 GC 分配量与阈值，而不只计算 Object 本体。
2. 根据存活量和分配速率调整下一次 GC 阈值，并以吞吐、峰值内存和停顿时间共同评价。
3. GC 时结合实际高水位收缩线程栈与大型容器，避免每次函数返回或容器清空都触发物理缩容。
4. 只有完整 GC 的停顿或吞吐被测量为问题时，再评估增量式或分代 GC。

### P3：较大改造与暂缓项

- 超宽寄存器、指令前缀或 spill：当前 scope/临时槽复用已经降低压力，只在真实函数触及 8 位槽上限时设计。
- 编译后第二遍通用优化 pass：upvalue 描述、行号和跳转都需要同步重写；先完成低风险的前端局部优化。
- JIT：当前解释器语义和对象协议仍在演进，暂不承担机器码后端、去优化和平台维护成本。
- 增量式／分代 GC、复杂 Class shape 和全局 inline cache：均等待压力数据证明必要性。
- 没有 profile 支持的微优化，以及仅对 Fibonacci 有利但使通用路径退化的特化。

## 验证清单

提交性能改动前后应保留相同脚本与构建参数，并至少完成：

```powershell
.\build.ps1 -Target test-vm
.\build.ps1 -Target test-compiler
.\build.ps1 -Target benchmark-fibonacci
```

高风险改动运行：

```powershell
.\build.ps1 -Target all-tests
```

结果记录应包含提交号、样本数、中位数、波动范围、字节码变化和测试结果。若优化依赖“Compiler 生成合法字节码”这一前提，也要确认相应路径没有暴露给宿主 API。
