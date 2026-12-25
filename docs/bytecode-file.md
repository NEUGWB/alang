# 字节码文件

`alang -o output.alc source.al` 只编译并保存字节码，不执行脚本。`alang output.alc arg1 arg2` 加载后执行；传给顶层 `...` 的命令行参数规则与运行 `.al` 文件相同。`-s output.alc` 反汇编而不执行，`-d output.alc` 可使用保存的源码行号和函数名调试。也可使用 `alang -o output.alc -c "代码"` 编译命令行字符串。

加 `--no-debug-info` 可在编译源码时不生成行号、局部变量表、upvalue 名和函数显示名。例如 `alang --no-debug-info -o output.alc source.al` 生成更小的文件；`alang --no-debug-info source.al` 和 `alang --no-debug-info -c "代码"` 则直接执行，不需要生成字节码文件。`-s` 也可以与此选项一起查看精简后的字节码。运行行为不变，但报错调用栈只显示 `<unknown>` 和函数编号，按行断点、按行单步和按名字查看局部变量不可用。源码路径仍保存在编译单元里供相对 `import` 定位，不属于可省略的调试信息。已有字节码不会在加载时被剥离；命令行不能对字节码文件使用 `--no-debug-info`，不论文件名是什么。

在 C++ 中，`VM::loadfile` 根据文件头加载源码或字节码（不看扩展名），并把 chunk closure 压栈；`VM::save_bytecode_file(chunk_slot, path)` 把它保存为文件。`VM::load_bytecode_file(path)` 显式从文件恢复 chunk closure 并压栈，但不调用。宿主侧 `Runtime::compile` / `Runtime::loadfile` 得到的 `Value` 可传给 `Runtime::save_bytecode_file(chunk, path)`；`Runtime::load_bytecode_file(path)` 返回已保活的 `Value`，随后用 `Runtime::call` 执行。脚本侧 `loadfile('module.alc')` 和 `import('module.alc')` 也走相同加载路径。保存接口只接受未捕获 upvalue 的顶层 chunk，不保存当前执行栈、全局变量、模块缓存或已运行的闭包实例。

C++ 可调用 `VM::loadstring(code, name, false)`、`VM::loadfile(path, false)`、`Runtime::compile(code, name, false)` 或 `Runtime::loadfile(path, false)` 直接编译无调试信息的源码；第三个或第二个参数默认是 `true`，保持原有行为。对已编译的字节码调用 `loadfile(path, false)` 不会修改它已有的元数据。

字节码格式以 `FF FE FD FC`（四个非法 UTF-8 字节）和 ASCII `ALANGBC 00` 作为魔数，紧接着是小端 32 位二进制格式版本号（当前为 2），然后是小端指令集编号。加载时只要首字节为 `FF`，就进入完整的字节码校验；否则按源码处理。`.alc` 只是建议的文件名，不决定文件类型；无扩展名的字节码可直接执行，名为 `.alc` 的源码仍按源码编译。此前以 `ALANGBC 00` 开头的旧文件不兼容，需要重新编译。

字节码还使用固定宽度小端字段和文件尾的 64 位校验值。它保存 source name、函数和类原型、每个函数的字节码、常量、行号、local/upvalue 调试信息。整数按 64 位位模式保存，浮点数按 IEEE 754 `double` 位模式保存；字符串按长度和原始字节保存，允许内嵌零字节。运行时指针不落盘，因此含有 Closure、Object 等指针常量的手写单元不能导出。源码的绝对路径会保留：从字节码加载后，相对 `import` 仍以原源码文件所在目录为基准，而非字节码文件所在目录。搬动源码目录时，这一基准不会自动重定位。

加载会检查大小上限（256 MiB）、魔数、版本、表边界、opcode、寄存器/常量/原型索引、跳转和调试区间，拒绝截断或不兼容的文件。格式与当前指令集版本绑定；更改 opcode 或运行语义时应更新格式版本并重新编译 `.alc`。校验不是完整的数据流证明，也不是安全沙箱：只运行可信来源的字节码文件，不应把不受信任的 `.alc` 当作安全输入。
