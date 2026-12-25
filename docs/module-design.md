# 模块与 chunk 加载设计

## 设计结论

alang 不引入 Python 式的专用 `ModuleObject` 编译模式。所有源码文件继续按现有规则编译成普通 chunk Closure；模块只是加载器赋予 chunk 的路径解析、单次执行、缓存和导出约定。

当前使用普通函数形式的加载入口：

```alang
var A = import('A.al')
```

若需要具名导出，可以显式创建并返回一个普通 Object：

```alang
class Exports {}
var exports = new Exports

exports.name = 'old'
exports.rename = fun(value) {
    exports.name = value
}

var private_counter = 0
exports.next = fun() {
    private_counter = private_counter + 1
    return private_counter
}

return exports
```

导入方得到的就是该 Object：

```alang
var A = import('A.al')
var rename = A.rename

rename('new')
print(A.name)
print(A.next())
```

Object field 中的函数沿用现有 callback 规则，不隐式接收 exports。`A.rename('new')` 与取出后的 `rename('new')` 具有相同语义；函数通过普通 closure 捕获 `exports`、`private_counter` 等 chunk local。

`import()` 与直接调用 chunk 一样保留实际返回值数量和顺序。模块也可以 `return first, second`，由导入方用 `var first, second = import('A.al')` 接收；只为产生副作用的模块可以不返回值。重复导入会直接返回首次执行时缓存的同一组结果，不会再次运行文件。单变量接收零返回值时按普通赋值规则得到 `null`，不代表模块实际返回了一个 `null`。

## 为什么不采用 Python 式 ModuleObject

### 保持一种编译和名字访问模型

专用 Module 模式会让同一份 AST 根据入口生成两套逻辑：普通 chunk 的顶层 `var` 是 local，Module 的顶层 `var` 是模块字段；嵌套函数也要在 local、upvalue、module binding 和 global 之间增加一层解析。Compiler、VM、调试信息和以后所有名字访问优化都必须长期判断当前编译的是 Module 还是 chunk。

alang 已经用统一的 chunk Closure 支持顶层 local、upvalue、`...`、多返回值、Thread、脚本侧 `loadfile`、宿主侧 load/do API 和命令行入口。模块导入不值得为隐式导出字段而复制这套执行模型。

### 保持所有文件入口的语义一致

Python 从命令行主文件开始就在 Module 环境中运行，`__main__` 与普通 import 文件采用相同底层模型。alang 当前的命令行文件、`VM::loadfile` 和 `VM::loadstring` 产生的都是普通 chunk closure。

如果仅让 `import` 使用 Module 编译模式，同一个文件会因加载入口不同而改变顶层变量的含义：

```text
alang A.al    顶层 var 是 chunk local
loadfile('A.al') 返回的 closure 中，顶层 var 是 chunk local
import(A.al)  顶层 var 是 module field
```

采用普通 chunk 返回值后，三种入口的编译和变量访问完全一致，区别只在调用者是否缓存并使用返回值。

### 现有对象和闭包已经覆盖模块表达能力

普通 Object 可以承载公开字段与函数，chunk local 可以保存私有状态，Closure 可以让导出函数在 chunk 返回后继续访问这些状态。因此专用 ModuleObject 不提供新的语言表达能力，只提供隐式导出这一项便利。

如果以后 exports 样板代码过多，可以增加普通运行库工厂或语法糖，但它们仍然生成和返回普通 Object，不改变 Compiler 与 VM 的名字解析模型。

### 加载功能不依赖 ModuleObject

模块名解析、相对路径、规范化标识、缓存、加载状态、循环依赖和 import 调用链都属于加载器。缓存的内容可以是 chunk 返回的普通 `Value`，不要求它是特殊 ModuleObject。

## 运行与生命周期

模块加载过程为：

```text
source file
    ↓ 使用现有 Compiler
chunk Closure
    ↓ call
零个或多个普通 Value
    ↓ cache
import() result
```

初始化 chunk Closure 只需存活到本次调用结束。返回的函数 Closure 会继续持有自己的 `CompiledUnit` 和所捕获的 chunk local；没有被缓存结果或其他可达值引用的初始化 Closure、代码和临时对象由 tracing GC 正常回收。

典型的长期引用关系是：

```text
module cache
    └── result values
            └── exports Object
                    └── field function Closure
                            ├── CompiledUnit
                            └── captured chunk locals
```

VM 的模块缓存参与 GC 标记。非空结果保存在 GC 管理的 `SlotBufferObject<Value>` 中，零返回值以空缓存项表示；缓存不限制结果类型或数量。缓存属于单个 VM；新的 VM 会重新执行模块。

## `import` 加载流程

`import(path)` 已实现为 VM 默认注册的 global CFunction，不是关键字，因此没有修改 Token、Parser、Compiler 或字节码。`path` 必须是字符串文件路径（通常带 `.al`），当前不做点号式模块名转换、自动补扩展名或资源包解析：

```text
import(request, importer)
    1. 按路径类别与搜索目录顺序定位文件
    2. 生成规范化的绝对模块标识
    3. 查询 VM 的模块缓存
    4. 已 Loaded：按原数量和顺序返回缓存的结果
    5. 正在 Loading：第一版报告循环导入错误
    6. 未加载：插入 Loading 记录
    7. 读取源码并按普通 chunk 编译
    8. 调用 chunk，取得零个或多个返回值
    9. 缓存全部返回值（包括零返回值），状态改为 Loaded
   10. 原样返回这些值
```

读取、解析、编译或执行失败时，本次模块不会进入成功缓存，并清除加载中状态；下一次 `import` 会重新尝试。由其加载且已经成功完成的其他模块仍保留在缓存中。循环依赖错误直接列出完整路径链；其他运行错误保留原模块与调用者的调用栈，加载/编译错误带来源文件名。

普通相对名称（例如 `import('lib/A.al')`）依次在调用脚本文件所在目录、宿主通过 `VM::add_import_directory` 添加的目录（添加顺序）、标准模块目录中查找。标准模块目录默认是可执行文件旁的 `modules`，宿主可用 `VM::set_standard_module_directory` 改写或传空路径关闭；`VM::clear_import_directories` 可清除宿主目录。配置目录会立即规范化为绝对路径，因此之后改变进程 cwd 不会改变搜索位置。**不会隐式搜索进程 cwd**。`loadstring`、REPL 或宿主直接调用没有真实脚本来源时，跳过脚本目录，仍可使用宿主目录和标准目录。

绝对路径只定位指定文件；以 `./`、`../` 开头或包含 `..` 分量的相对路径只基于调用脚本所在目录，不回退到其他搜索目录。此类路径在没有真实脚本来源时直接报错。Windows 的驱动器相对路径同样不接受。普通相对名称找不到时报告搜索失败；所有形式均不自动补 `.al`。成功定位后，缓存键使用 `weakly_canonical` 生成的绝对路径；相同文件经不同名称导入只执行一次，已有路径中的符号链接按系统规则解析。`loadfile` 读取时也记录规范化的绝对来源路径，以免后续宿主改变 cwd 影响该文件内的导入。路径大小写由宿主文件系统规则决定，不额外做跨平台大小写折叠。`loadfile` 和命令行直接运行不查询或填充 import 缓存。

## 循环导入

仅在 chunk 执行结束后缓存其返回值，无法向循环中的另一方提供尚未返回的结果：

```text
A starts → imports B
B starts → imports A
A has not returned exports yet
```

第一版对此检测 `Loading` 状态并报告带 import 链的循环依赖错误，避免暴露不明确的半初始化状态。

如果以后确认必须支持循环导入，仍然不需要 Module 编译模式。加载器可以预创建一个普通 exports Object，在执行前放入缓存，并通过 chunk 已有的 `...` 传入：

```alang
var exports = ...

exports.name = 'A'
exports.run = fun() {
    # ...
}

return exports
```

若将来提供这种显式的预创建对象协议，应要求 chunk 的第一个结果仍是同一个 exports Object；其他返回值如何在循环中暴露、零返回模块如何参与循环，以及“缺失字段是正常缺失还是尚未初始化”都需要另行定义。在这些语义确定前，不提前支持部分初始化模块。

预创建对象依然是普通 `ObjectInstance`，只需由加载器使用一个内部 Class 创建，不需要新增 `ValueType::Module`、`ModuleObject`、模块专用字节码或模块专用 Parser。

## 分阶段实现

### V1：普通 chunk 导入（已完成）

- 注册 global `import(path)`。
- 使用现有 Parser、Compiler、Closure、调用和多返回值机制。
- 原样返回并缓存 chunk 的零个或多个结果，允许仅产生副作用的模块。
- 以规范化文件身份缓存结果，保证同一模块只执行一次。
- 保存 `Loading` / `Loaded` 状态，遇到循环导入直接报错。
- 覆盖导出函数、私有 local 捕获、零/多返回值、重复 import、跨目录相对路径、缓存 GC 保活及失败重试测试。

### V2：完善加载身份与诊断（部分完成）

- [x] `CompiledUnit` 保存真实或虚拟来源名；相对路径基于导入者解析。
- [x] 规范化绝对路径作为缓存键，循环错误列出导入链；失败不缓存且可重试。
- [ ] 可选的宿主源码加载接口、非文件模块来源及更丰富的加载/编译诊断。

### V3：按需支持循环导入

- 加载器预创建普通 exports Object。
- 通过 chunk 的 `...` 传入，不增加隐藏参数或新编译模式。
- 设计显式协议，定义预创建对象与零/多返回值的关系后再实现。
- 定义半初始化字段的访问错误和失败清理规则。

### V4：便利接口或语法糖

- 可提供 exports Object 工厂，减少每个模块声明空 Class 的样板。
- 根据实际使用决定是否增加静态 import 语法、显式 export 语法或 lint 规则。
- 任何语法糖仍然落到普通 chunk 和显式返回值；需要具名导出时可用普通 Object，不改变底层执行模型。

## 明确不做的设计

当前模块路线不引入：

- `CompileMode::Module`；
- 顶层 `var` 自动变成模块字段；
- `GetModuleSlot` / `SetModuleSlot` 字节码；
- 专用 `ModuleObject` 或 `ValueType::Module`；
- Module 专用 Parser 或 AST；
- 未声明赋值静默创建 global 或导出字段。

如果将来 benchmark 证明 exports 成员查找是热点，应优化现有通用成员缓存或对象存储，而不是先建立第二套模块变量访问指令。
