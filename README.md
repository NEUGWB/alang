# alang

alang 是一个使用 C++17 实现的实验性动态脚本语言。目前包含表达式与控制流、字符串库、callable iterator 的 `for (... in ...)`、词法作用域、闭包、多返回值与变参、Class/Object 和单继承、CFunction、追踪式 GC，以及支持 `yield` 的有栈 Thread。

## 构建与运行

开发环境需要 Visual Studio 2022、Desktop development with C++ 工作负载和 PowerShell。项目根目录的构建脚本默认自动进入 x64 MSVC 环境：

```powershell
.\build.ps1 -Target alang
.\build.ps1 -Target alang-release
.\build.ps1 -Target all-tests
```

32 位构建使用 `-Architecture x86`，产物单独放在 `build/x86/`，不会覆盖默认的 x64 产物：

```powershell
.\build.ps1 -Target all-tests -Architecture x86
.\build.ps1 -Target library-release -Architecture x86
```

`all-tests` 只构建测试及解释器，不自动运行测试。构建、测试命令及指针长度变化的影响见 [32 位构建与兼容性检查](docs/x86-build.md)。

默认的 Debug 解释器位于 `build/alang.exe`；`-Target alang-release` 另外生成优化过的 `build/alang_release.exe`，不会覆盖 Debug 版：

```powershell
.\build\alang.exe
.\build\alang.exe path\to\program.al arg1 arg2
.\build\alang.exe -c "print('hello')"
.\build\alang.exe -s path\to\program.al
.\build\alang.exe -s -c "print('compiled but not executed')"
.\build\alang.exe -d path\to\program.al
.\build\alang.exe -o path\to\program.alc path\to\program.al
.\build\alang.exe --no-debug-info -o path\to\program.alc path\to\program.al
.\build\alang.exe --no-debug-info path\to\program.al
.\build\alang.exe path\to\program.alc arg1 arg2
.\build\alang.exe -s path\to\program.alc
```

不带参数时进入 REPL。顶层声明会跨输入保留，裸表达式会自动输出结果；函数、Class 和多行代码块可以在续行提示符中输入。向非终端 stdin 传入代码时不输出 banner 和提示符，便于管道调用。

`-d` 启动源码断点调试器并在 chunk 入口暂停。暂停后使用 `print`/`p` 查看变量，使用
`break`/`b` 加行号设置或取消断点，使用 `continue`/`c` 继续运行。`next`/`n` 单步越过一行，
`stepi`/`si` 单步执行一条字节码，`step`/`s` 进入当前行调用的脚本函数，`finish`/`f`
运行到当前脚本函数返回。

## 文档

- [调试器使用指南](docs/debugger.md)
- [语法、运行时与构建说明](docs/grammar.md)
- [内存与 GC 分配方式](docs/memory-management.md)
- [32 位构建与兼容性检查](docs/x86-build.md)
- [实现路线图与 TODO 优先级](docs/roadmap.md)
- [PvZ 迁移后的近期实施计划](docs/post-migration-plan.md)
- [性能优化记录与计划](docs/performance.md)
- [模块与 chunk 加载（import）](docs/module-design.md)
- [标准库结构与实现优先级](docs/standard-library.md)
- [CFunction 扩展指南](docs/cfunction-extension.md)
- [字节码文件与加载](docs/bytecode-file.md)
- [在 C++ 中嵌入 alang](docs/embedding.md)
- [pvztoolkit 从 Lua 迁移到 alang 的方案](docs/pvztoolkit-migration.md)
- [VS Code 语法高亮](editors/vscode/README.md)
