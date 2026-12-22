# 32 位构建与兼容性检查

## 构建与运行

使用 Visual Studio 2022 的 x64 宿主编译器，选择 x86 目标；需要安装 MSVC x64/x86 C++ 工具。

在项目根目录运行：

```powershell
# 解释器和全部测试；这里只构建，不执行测试。
.\build.ps1 -Target all-tests -Architecture x86

# 优化版静态库。
.\build.ps1 -Target library-release -Architecture x86

# 单独构建解释器或普通静态库。
.\build.ps1 -Target alang -Architecture x86
.\build.ps1 -Target library -Architecture x86

.\build\x86\alang.exe -c "print(__version__)"

$testNames = @('value', 'vm', 'token', 'parser', 'compiler', 'embed', 'cli')
foreach ($testName in $testNames) {
    & ".\build\x86\test_$testName.exe"
    if ($LASTEXITCODE -ne 0) { throw "test_$testName failed" }
}
```

`-Architecture` 可选 `x64`、`x86`，默认仍为 `x64`。x64 产物继续位于 `build/`，x86 的 EXE、LIB、OBJ、PDB 全部位于 `build/x86/`，避免不同架构混用。

32 位宿主应链接 `build/x86/alang.lib` 或 `build/x86/alang_release.lib`；不能把它们链接到 64 位宿主。现有 VS Code 构建任务和 IntelliSense 默认仍为 x64。

### 与宿主匹配运行库

静态库和宿主还需使用一致的 MSVC CRT / STL 调试配置。可显式指定 `-RuntimeLibrary MT`、`MTd`、`MD`、`MDd`；默认 `Default` 不追加 CRT 选项，保留原来的构建行为。这里的 `library` / `library-release` 控制优化参数，不会自动替调用者选择 Debug CRT。

```powershell
# pvztoolkit 的 Release / Debug 接入使用这两种组合。
.\build.ps1 -Target library-release -Architecture x86 -RuntimeLibrary MT
.\build.ps1 -Target library -Architecture x86 -RuntimeLibrary MTd
```

显式 CRT 配置独立存放：上述产物分别为 `build/x86/MT/alang_release.lib` 和 `build/x86/MTd/alang.lib`。x64 对应 `build/MT/`、`build/MTd/` 等目录；测试、OBJ、PDB 也放入同一个配置目录，避免混用。

为 pvztoolkit 接入新增这组选项后，额外构建并通过了 x86 `/MTd` 的全部 7 组测试，以及 pvztoolkit 的 `/MT`、`/MTd` 离线绑定与协程测试。`/MTd` 会启用 Debug STL，其容器尺寸可能大于下表默认配置的测量值。

## 本机结构尺寸

以下是 2026-12-22 在本机 VS2022 / MSVC 19.38、当前测试构建参数下的 `sizeof` 实测，单位为字节。含 STL 容器的结构会受编译器、标准库和调试配置影响，不应把这些尺寸当作固定 ABI。

| 类型 | x64 | x86 |
| --- | ---: | ---: |
| 对象指针 / CFunction 函数指针 / size_t | 8 | 4 |
| Value | 16 | 16 |
| Object | 24 | 12 |
| StringObject | 40 | 20 |
| ClosureObject | 88 | 48 |
| UpvalueObject | 48 | 32 |
| FrameInfo | 32 | 28 |
| Stack | 24 | 16 |
| FieldObject | 96 | 52 |
| ClassObject | 192 | 108 |
| ObjectInstance | 104 | 56 |
| Thread | 296 | 172 |
| CompiledUnit | 104 | 60 |

`test_value` 会打印这些尺寸，便于以后重复比较。表中不包括尾随数据、容器分配的内存和内存分配器开销。

## 指针长度变化的影响

- `Value` 仍为 15 字节 payload 加 1 字节类型，`alignof(Value) == 1`，类型偏移仍为 15。`Int` 仍是 `int64_t`，`Float` 仍是 `double`，短字符串容量仍为 14 字节；32 位编译不改变脚本数值范围。
- 对象指针通过 `memcpy` 按 `sizeof(Object*)` 存取，x86 只使用 payload 的前 4 字节，不会把其余字节解释为指针。回归测试特意把剩余 payload 写成非零值，检查指针读取、字段键比较、哈希和 GC 标记。
- 原生函数指针保存在 `ClosureObject` 的 union 中；函数地址输出和错误栈使用 `uintptr_t`，不会先转换成固定 32 位整数。字节码入口的 `uint64_t` 是代码位置，不是原生指针，不因目标位数而改变。
- 长字符串和闭包尾随存储按实际 `sizeof` 计算分配量；闭包 upvalue 指针数组的每项从 8 字节变成 4 字节。GC 仍追踪原生指针，open upvalue 仍保存线程和栈索引，不依赖 Value 的裸地址。
- Value 栈和 array 的元素仍是 16 字节，因此元素存储不会减半；调用帧、对象头和指针容器会缩小。对象更小也会影响按分配字节数触发 GC 的时机，但没有改变 GC 策略。
- `size_t` 变为 32 位。脚本传入的 64 位长度、偏移和索引必须先做范围检查，再转换成 `size_t`，否则 `4294967296` 会截断成 0。内存上限也显著降低；本次没有进行耗尽地址空间的压力测试。
- 指令编码仍是 32 位。C++ 对象、指针、STL 容器和调用 ABI 不具备跨架构二进制兼容性，宿主及扩展必须与所链接的 alang 库使用相同目标架构。

## 本次发现并修复的问题

1. 字段哈希中用条件表达式选择 32/64 位常量，但两个分支各自做 `size_t{...}` 初始化。即使 64 位分支不会执行，x86 仍会因为窄化初始化而编译失败。现在先选择常量，再显式转换为 `size_t`，保留各架构原本使用的常量。
2. `debug.getlocal`、`debug.getupvalue` 将脚本整数直接转成 `size_t`。实测 x86 下 `debug.getlocal(0, 4294967296)` 错误读到了第一个局部变量。现在过大的 level/index 与普通越界一致，返回零个值，不会绕回有效索引。
3. 调用帧数量是 `int`，部分深度比较使用 `size_t`；统一了相关比较的类型，消除 x86 的有符号/无符号警告，没有增加字节码执行的范围检查。

## 验证范围

- x86 和 x64 均重新构建并通过 `value`、`vm`、`token`、`parser`、`compiler`、`embed`、`cli` 共 7 组测试。
- x86 Release 静态库构建成功；另将 `value`、`compiler`、`embed` 测试链接该库并保留测试断言，3 组全部通过。`dumpbin` 确认解释器为 PE32 / x86，Release 库对象也为 x86。
- 新增 `tests/scripts/compiler/pointer_width.al`，覆盖超过 32 位的整数键、数组索引、bytes 偏移、字符串操作，以及调试接口的 level/index。
- `test_value` 增加指针 payload、64 位整数、CFunction 捕获、闭包尾随分配量和显式 GC 检查；既有测试继续覆盖多级 upvalue、调用帧扩容、协程、错误恢复和宿主交互。
- 本次未运行 benchmark；不能据此推断 x86 与 x64 的性能差异。两种目标都是小端 x86 系列，本次也不代表已验证大端或 ARM 平台。
