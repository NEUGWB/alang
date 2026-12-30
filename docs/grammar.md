# alang 语法实现记录

本文档记录当前词法器与表达式解析器已经实现的规则。代码实现以
[`token.h`](../src/alang/token.h) 和 [`parser.h`](../src/alang/parser.h) 为准；修改语法时，应同步更新代码、测试和本文档。

## 1. 处理流程

源码按以下顺序处理：

```text
source text
    ↓
TokenStream（逐字符状态机、惰性生成 Token）
    ↓
Parser（按优先级解析表达式）
    ↓
Expr AST
    ↓
Compiler（AST 生成 VM 字节码）
    ↓
VM
```

`TokenStream` 不预先生成完整 Token 数组，只保存当前位置和当前 Token：

```cpp
TokenStream tokens(source);

tokens.get();      // 读取当前 Token，不推进
tokens.next();     // 推进到下一个 Token
tokens.consume();  // 返回当前 Token，然后推进
tokens.done();     // 是否到达源码末尾
```

## 2. Token 类型

当前共有七类 Token：

| 类型 | 含义 | 示例 |
| --- | --- | --- |
| `Id` | 标识符 | `name`、`value_1` |
| `Key` | 关键字 | `fun`、`return`、`null` |
| `Op` | 运算符或分隔符 | `+`、`>=`、`(` |
| `Int` | 整数字面量 | `42`、`1_000`、`0xFF`、`0o77`、`0b1010` |
| `Float` | 浮点字面量 | `3.14`、`1_234.56`、`1.2e-3` |
| `String` | 字符串字面量 | `'hello'`、`'''multi\nline'''` |
| `Newline` | 语句换行分隔符 | `\n`、`\r\n` |

每个 Token 同时保存原始文本、起始行号和起始列号。行列号从 `1` 开始。数字和字符串 Token 还保存已解码的 `LiteralValue`；扫描、校验和转换都在 token 层完成，Parser 直接将该值移入 Literal AST，不再重复解码。

## 3. 空白和注释

空格和制表符只用于分隔 Token，本身不生成 Token。通常换行会生成一个规范化为 `"\n"` 的 `Newline` Token，供解析器分隔语句；Windows 的 `\r\n` 只生成一个换行 Token，单独的 `\r` 也按换行处理。未闭合的 `()` 或 `[]` 内，换行只是空白，因此实参、形参、分组表达式、条件和下标表达式可以跨行；嵌套的 `{}` 会恢复换行分隔，保证匿名函数体等块内的语句仍可用换行分隔。关闭对应括号后恢复外层规则，源码行列号照常推进。

注释以 `#` 开始，持续到当前行末尾：

```alang
1 + 2 # 这一部分是注释
```

换行不属于注释内容；行尾注释之后仍按当前位置的括号规则处理换行：语句区域生成 `Newline`，未闭合的 `()` 或 `[]` 内作为空白。当前不支持 `//` 或 `/* ... */` 注释。

## 4. 标识符和关键字

标识符规则：

```ebnf
Letter          = "A" ... "Z" | "a" ... "z" ;
Digit           = "0" ... "9" ;
IdentifierStart = Letter | "_" ;
IdentifierBody  = Letter | Digit | "_" ;
Identifier      = IdentifierStart, { IdentifierBody } ;
```

即：

- 必须由英文字母或下划线开头；
- 后续可以包含英文字母、数字和下划线；
- `?` 和 `!` 不属于标识符，它们始终按照运算符处理；
- 当前不支持中文等 Unicode 标识符。

扫描出标识符后，按以下顺序查询 `src/alang/token.h` 文件顶部的表：

1. 存在于 `KEYWORD_OPERATORS` 时生成 `Op`；
2. 否则，存在于 `KEYWORDS` 时生成 `Key`；
3. 两张表都不存在时生成 `Id`。

当前 `KEYWORD_OPERATORS` 包含 `and`、`is` 和 `or`。它们仍采用标识符的字符规则扫描，但进入解析器时与符号运算符一样都是 `Op`。这样解析器只需处理一种运算符 Token，以后也可以直接向该表添加其他关键字运算符。

当前关键字如下：

```text
and break class const continue
else elseif extends false fn for fun if in
is let new not null or
return true var while yield
```

## 5. 数字字面量

支持十进制整数、带显式前缀的十六/八/二进制整数，以及十进制小数和科学计数法。各部分的下划线只能出现在两个合法数字之间；十六进制中的 `a`–`f` / `A`–`F` 也属于数字。

```ebnf
HexDigit  = Digit | "a" ... "f" | "A" ... "F" ;
OctDigit  = "0" ... "7" ;
BinDigit  = "0" | "1" ;
DigitPart = Digit, { ["_"], Digit } ;
HexPart   = HexDigit, { ["_"], HexDigit } ;
OctPart   = OctDigit, { ["_"], OctDigit } ;
BinPart   = BinDigit, { ["_"], BinDigit } ;
Integer   = DigitPart
          | ("0x" | "0X"), HexPart
          | ("0o" | "0O"), OctPart
          | ("0b" | "0B"), BinPart ;
Exponent  = ("e" | "E"), ["+" | "-"], DigitPart ;
Float     = DigitPart, ".", DigitPart, [Exponent]
          | DigitPart, Exponent ;
Number    = Integer | Float ;
```

额外约束：

- 小数点前后都需要数字；不支持 `.5`、`7.` 形式的 Float。小数和指数只适用于十进制，不支持十六进制浮点数；
- 进制前缀后必须有至少一位该进制的数字。`0123` 仍是十进制 `123`，八进制必须写 `0o123`；
- 指数可以带正负号，但必须有十进制数字；出现小数点或指数即生成 `Float`，例如 `1e0` 也是浮点数；
- `_` 不能连续、不能紧邻前缀/小数点/指数标记/正负号，也不能位于末尾；
- 不接受数字尾缀。`0b102`、`0o78`、`0xG`、`42abc`、`1__2`、`1e+` 都在词法层报错，不拆成数字和标识符；
- token 层去掉前缀、分隔符后，用与系统 locale 无关的 `std::from_chars` 转换为 `int64_t` 或 `double`；
- 整数字面量本身的范围是 `0..9223372036854775807`，所有进制相同；越界报错，不把高位当作符号位。负号仍是独立一元运算符，最小 Int 可写成 `-0x7fff_ffff_ffff_ffff - 1`；
- 浮点数可表示的次正规数仍然有效；超出 `double` 转换范围（包括过小而无法表示的数）报错。这些字面量诊断不改变普通整数运算溢出不作为语言异常的规则。

示例：

| 源码 | Token 结果 |
| --- | --- |
| `42` | `Int("42")` |
| `1_000` | `Int("1_000")`，AST 值为 `1000` |
| `0xDEAD_beef` | `Int("0xDEAD_beef")`，AST 值为 `3735928559` |
| `0o7_7` | `Int("0o7_7")`，AST 值为 `63` |
| `0B10_1010` | `Int("0B10_1010")`，AST 值为 `42` |
| `12.34` | `Float("12.34")` |
| `1_234.56` | `Float("1_234.56")`，AST 值为 `1234.56` |
| `1e3` | `Float("1e3")`，AST 值为 `1000.0` |
| `1_2.5_0E-0_1` | `Float("1_2.5_0E-0_1")`，AST 值为 `1.25` |
| `7.` | `Int("7")`、`Op(".")` |
| `1.2.3` | `Float("1.2")`、`Op(".")`、`Int("3")` |

当前没有规定下划线分组必须为三位，因此 `1_2` 也是合法整数。逗号只作为运算符处理。

## 6. 字符串字面量

普通字符串使用单引号开头和结尾；多行字符串使用三个连续的单引号开头和结尾：

```ebnf
String       = "'", { StringChar | Escape }, "'"
             | "'''", { MultilineChar | Escape }, "'''" ;
Escape       = "\\", ("'" | '"' | "\\" | "0" | "a" | "b" | "f" | "n" | "r" | "t" | "v")
             | "\\x", HexDigit, HexDigit ;
```

`StringChar` 不包括单引号、反斜杠和源码中的实际换行。`MultilineChar` 可以包含单个或连续两个单引号和实际换行；只有三个连续、未转义的单引号结束多行字符串。两种形式共用下列转义：

| 状态 | 源码写法 | 解码结果 |
| --- | --- | --- |
| ✓ | `\'` | 单引号 |
| ✓ | `\"` | 双引号（单引号字符串中也可直接写 `"`） |
| ✓ | `\\` | 一个反斜杠 |
| ✓ | `\0` | NUL 字节 |
| ✓ | `\a` | 响铃，`0x07` |
| ✓ | `\b` | 退格，`0x08` |
| ✓ | `\f` | 换页，`0x0C` |
| ✓ | `\n` | 换行，`0x0A` |
| ✓ | `\r` | 回车，`0x0D` |
| ✓ | `\t` | 水平制表，`0x09` |
| ✓ | `\v` | 垂直制表，`0x0B` |
| ✓ | `\xHH` | 恰好两位十六进制数字表示的原始字节，`00..FF` |
| 未实现 | `\u...` / `\U...` | Unicode 码点转义 |
| 未实现 | `\ddd`（除独立的 `\0` 外） | 八进制转义 |
| 未实现 | 反斜杠加源码换行、raw 字符串 | 续行及其他字符串形式 |

例如：

```alang
'it\'s'
'C:\\logs\\'
'line one\nline two'
'A\0B'
'\x41\x42' # AB
'''line one
line two'''
```

Token 的 `text` 保留原始文本，例如 `'it\'s'`；`value` 保存解码后的 `it's`。转义产生的换行不改变源码行列号；`\0` 和 `\x00` 不会截断字符串，长度和成员操作按完整字节序列处理。

`\x` 必须恰好读两位，不会贪婪吞掉后续十六进制字符，所以 `'\x4142'` 是 `A42`。`\0` 只读一位，所以 `'\01'` 是 NUL 后接字符 `1`，不是八进制转义。原始 UTF-8 文本照常保留，`\xHH` 只表示字节，不自动编码 Unicode。

未知转义、非法/不足两位的 `\xHH`、未闭合引号会在词法层报错。实际源码换行不能出现在普通单引号字符串内（即使前面有反斜杠）；多行字符串则原样保留 LF、CRLF 或 CR，不自动去掉首尾换行或缩进。源码在字符串中结束时仍标记为未完成输入，以兼容 REPL。`token.cpp` 顶部的 `STRING_ESCAPES` 表集中保存单字符转义，`read_string()` 状态机处理字节转义，Parser 不参与解码。

## 7. 运算符

运算符采用“最长合法前缀”的规则：

1. 当前字符必须属于 `OPERATOR_CHARS`；
2. 在 `OPERATORS` 表中查找当前位置能够匹配的最长运算符；
3. 生成一个 `Op` Token，并从匹配末尾继续扫描。

当前运算符字符集合为：

```text
+ - * / % = < > ! & | ~ ? : . , ; ( ) [ ] { } @
```

当前合法运算符表为：

```text
... <<= >>= //= **= ??= &&= ||= ::=
== != <= >= && || ++ -- += -=
*= /= %= ~= -> => :: << >> &= |=
?? ?. ** //
+ - * / % = < > ! & | ~ ? : . , ;
( ) [ ] { } @
```

`KEYWORDS`、`KEYWORD_OPERATORS` 和 `OPERATORS` 是词法层的保留表，不等同于当前解析器已经实现的完整语法。表中可以提前保留 `for`、`yield`、`...`、复合赋值等名称或符号；现阶段语言仍在扩展，不要求为了与解析器当前能力完全一致而删除这些保留项。某个 Token 是否已经具有语言语义，以解析器、编译器和本文对应章节为准。

复合运算符优先于其较短前缀，同时允许独立标点直接相邻。例如：

```text
a>=b  → Id("a"), Op(">="), Id("b")
a+++b → Id("a"), Op("++"), Op("+"), Id("b")
()    → Op("("), Op(")")
).    → Op(")"), Op(".")
```

## 8. Literal 语法

解析器目前接受以下 Literal：

```ebnf
Literal = Number | String | "null" | "true" | "false" ;
```

Literal AST 使用以下 C++ 类型保存值：

| 语法 | AST 值类型 |
| --- | --- |
| 整数 | `int64_t` |
| 浮点数 | `double` |
| 字符串 | `std::string` |
| `null` | `std::nullptr_t` |
| `true` / `false` | `bool` |

普通 `Id` 可以作为表达式的 primary，生成 `IdentifierExpr`。解析阶段只记录变量名；名称是否已声明以及变量值的类型由后续语义分析处理。

## 9. 表达式

当前表达式语法为：

```ebnf
Exp            = Conditional ;
Conditional    = Subexpr, [ "?", Exp, ":", Exp ] ;
Subexpr        = UnaryOp, Subexpr
               | Postfix, { BinaryOp, Subexpr } ;
UnaryOp        = "+" | "-" | "~" | "!" ;
BinaryOp       = "+" | "-" | "*" | "/" | "//" | "%"
               | "&" | "|" | "~" | "<<" | ">>"
               | "==" | "!=" | "<" | "<=" | ">" | ">="
               | "is"
               | "and" | "or" | "??" ;
Postfix        = Primary, { MemberAccess | IndexAccess | CallArguments } ;
MemberAccess   = ".", Identifier ;
IndexAccess    = "[", Exp, "]" ;
CallArguments  = "(", [ Exp, { ",", Exp } ], ")" ;
CallExpression = Primary, { MemberAccess | IndexAccess | CallArguments }, CallArguments ;
Primary        = Literal
               | Identifier
               | VarargsExpression
               | NewExpression
               | FunctionExpression
               | ArrowFunction
               | ObjectExpression
               | ArrayExpression
               | "(", Exp, ")" ;
NewExpression  = "new", Identifier ;
FunctionExpression = "fun", "(", [ ParameterList ], ")", FunctionBody ;
ArrowFunction = Identifier, "=>", Exp
              | "(", [ ParameterList ], ")", "=>", Exp ;
FunctionBody   = Block | "=>", Exp ;
VarargsExpression = "..." ;
ObjectExpression = "{", [ ObjectFieldList ], "}" ;
ArrayExpression = "[", [ Exp, { ",", Exp }, [ "," ] ], "]" ;
Literal        = Number | String | "null" | "true" | "false" ;
```

函数调用、成员访问和动态下标属于最高优先级的后缀表达式，可以任意连续组合，例如 `factory().value[key]`、`text.sub(0, 2)` 和 `callbacks[name](value)`。普通调用目标在运行时必须求值得到 `Function` Value；成员方法调用由接收值的成员表分派。

`new` 后面只接受保存 Class Value 的变量名，例如 `new Counter` 或 `new Alias`。语言有意不设置专门的构造函数语法，当前也不接受参数和括号；`new Counter()` 会在解析阶段报错。创建结果是一个 Object Value，仍可继续使用成员后缀，例如 `(new Counter).value`。用户现在可以显式调用普通 `init` 方法；以后若需要自动初始化，可由统一的元方法协议接管 `new`，而不增加独立构造函数机制。

`Subexpr` 的具体分组由 Lua 风格的左右绑定强度表决定：

| 优先级（高到低） | 运算符 | 结合性 | `(left, right)` |
| --- | --- | --- | --- |
| 一元 | `+ - ~ !` | 前缀 | `UNARY_PRIORITY = 14` |
| 13 | `* / // %` | 左 | `(13, 13)` |
| 12 | `+ -` | 左 | `(12, 12)` |
| 9 | `<< >>` | 左 | `(9, 9)` |
| 8 | `&` | 左 | `(8, 8)` |
| 7 | `~` | 左 | `(7, 7)` |
| 6 | `|` | 左 | `(6, 6)` |
| 5 | `== != < <= > >= is` | 左 | `(5, 5)` |
| 4 | `and` | 左 | `(4, 4)` |
| 3 | `or` | 左 | `(3, 3)` |
| 2 | `??` | 右 | `(2, 1)` |
| 0 | `? :` | 右 | 条件、真分支、假分支 |

这里没有幂运算符 `^`；不等于运算符使用 `!=`，不使用 Lua 的 `~=`。一元 `+`、`-`、`~`、`!` 分别表示正、负、按位取反和逻辑非。`~` 同时可作二元按位异或，具体形式由它出现的位置决定。

三目表达式 `condition ? when_true : when_false` 的优先级低于 `??`，按右结合解析：`a ? b : c ? d : e` 等价于 `a ? b : (c ? d : e)`。条件只求值一次，按统一布尔转换规则判断；只执行选中的分支，表达式结果是该分支的单个值。分支即使直接调用返回多个值的函数，三目表达式本身也只提供一个值；需要展开时仍应直接使用函数调用。

例如：

```text
1 + 2 * 3 - 4 / 2
```

生成的结构等价于：

```text
(-
  (+ 1 (* 2 3))
  (/ 4 2))
```

解析入口：

```cpp
std::unique_ptr<Expr> expression = Parser(source).parse_exp();
```

该入口要求整个输入恰好是一条表达式；表达式结束后仍有 Token 会报告错误。

### 9.1 Lua 风格优先级爬升

`parse_exp()` 使用 Lua 风格的优先级爬升算法。每个二元运算符在 `BINARY_PRIORITIES` 表中具有两个绑定强度：

```cpp
struct BinaryPriority {
    string_view op;
    uint8_t left;
    uint8_t right;
};
```

核心规则为：

```text
subexpr(limit):
    left = unary subexpr(UNARY_PRIORITY) 或 primary
    while 当前二元运算符.left > limit:
        op = 当前运算符
        right = subexpr(op.right)
        left = Binary(op, left, right)
    if limit == 0 且当前是 '?':
        解析真分支，消费 ':'，解析假分支
        left = Conditional(left, 真分支, 假分支)
    return left
```

- `left == right` 时，同优先级运算符不会进入右侧递归，因而形成左结合；
- `left > right` 时，同优先级运算符可以进入右侧递归，因而形成右结合；
- 一元运算符通过固定的 `UNARY_PRIORITY` 控制它与二元运算符的相对绑定强度；
- 遇到优先级不高于 `limit` 的运算符时不消费它，将它留给上一层递归处理。

原来的分层表达式递归下降实现已经删除，避免同时维护两套表达式优先级。后续的语句、函数、类和模块等主体语法仍采用递归下降；递归下降解析到需要表达式的位置时，调用这一个优先级爬升入口。

## 10. 语句与程序

变量声明、赋值、控制流、函数和类定义属于语句层，使用递归下降分派：

```ebnf
Program        = { Separator }, [ StatementList ], { Separator } ;
StatementList  = Statement, { Separators, Statement } ;
Separators     = Separator, { Separator } ;
Separator      = Newline | ";" ;
Statement      = VarDecl | Assign | CompoundAssign | MemberAssign | IndexAssign | BlockStatement | IfStatement
               | WhileStatement | ForStatement | BreakStatement | ContinueStatement
               | FunctionDefinition | ClassDefinition | ReturnStatement | YieldStatement
               | ExpressionStatement ;
VarDecl        = "var", IdentifierList, "=", ExpressionList ;
Assign         = IdentifierList, "=", ExpressionList ;
CompoundAssign = ( Identifier | MemberTarget | IndexTarget ), CompoundOp, Exp ;
CompoundOp     = "+=" | "-=" | "*=" | "/=" | "//=" | "%=" | "&=" | "|="
               | "~=" | "<<=" | ">>=" | "??=" ;
IdentifierList = Identifier, { ",", Identifier } ;
ExpressionList = Exp, { ",", Exp } ;
MemberAssign   = MemberTarget, "=", Exp ;
MemberTarget   = Primary, { MemberAccess | IndexAccess | CallArguments }, MemberAccess ;
IndexAssign    = IndexTarget, "=", Exp ;
IndexTarget    = Primary, { MemberAccess | IndexAccess | CallArguments }, IndexAccess ;
IfStatement    = "if", "(", Exp, ")", Block,
                 { "elseif", "(", Exp, ")", Block },
                 [ "else", Block ] ;
WhileStatement = "while", "(", Exp, ")", Block ;
ForStatement   = "for", "(", IdentifierList, "in", Exp, ")", Block ;
BreakStatement = "break" ;
ContinueStatement = "continue" ;
FunctionDefinition = "fun", Identifier, "(", [ ParameterList ], ")", FunctionBody ;
ClassDefinition = "class", Identifier, [ "extends", Identifier ],
                  "{", { Separator },
                  [ ClassMember, { Separators, ClassMember } ],
                  { Separator }, "}" ;
ClassMember    = ClassMethod ;
ClassMethod    = "fun", Identifier, "(", [ ParameterList ], ")", Block ;
ParameterList  = "..." | Identifier, { ",", Identifier }, [ ",", "..." ] ;
ReturnStatement = "return", [ ExpressionList ] ;
YieldStatement  = "yield", [ ExpressionList ] ;
ExpressionStatement = CallExpression ;
BlockStatement = Block ;
Block          = "{", { Separator }, [ StatementList ],
                 { Separator }, "}" ;
Identifier     = IdentifierStart, { IdentifierBody } ;
```

赋值只属于语句语法，不属于 `Exp`，因此没有返回值，也不能嵌入下标、参数或其他表达式；`object[key] = value` 同样是一条独立的下标赋值语句。

复合赋值只接受单个变量、点号成员或方括号成员目标，例如 `count += 1`、`object.total *= 2`、`array[index] -= 1`。它先求出目标位置并读取旧值，再求右侧表达式，使用对应的现有二元运算（包括已有的运算元方法）计算结果，成功后才写回；接收者和下标表达式各只求值一次。`~=` 对应按位异或 `~`，不等于仍写作 `!=`。不支持多目标复合赋值，也不提供 `**=`、`&&=`、`||=` 等尚无对应二元运算语义的形式。

`target ??= value` 也只用于单个变量、点号成员或方括号成员。它先定位目标并读取一次旧值；旧值不是 `null` 时不求右侧、不写回，即使旧值是 `false` 或空字符串也是如此。只有旧值为 `null` 才求右侧并赋值，等价于对目标位置执行一次 `target = target ?? value`，但接收者和下标表达式各只求值一次。读取和写入成员沿用普通的 `__get` / `__set` 规则；冻结对象的缺失字段读取仍会报错。

示例：

```alang
var total = 1 + 2 * 3
total = total + 1
print(total)

# 所有右值先求值再写回，因此可以直接交换
var left = 1
var right = 2
left, right = right, left

# 多条语句也可以使用分号分隔
var value = 1; value = value + 2; print(value)

if ( value == 1 ) {
    print('first')
} elseif ( value == 2 ) {
    print('second')
} else {
    print('other')
}

while ( value < 10 ) {
    value = value + 1
    if ( value == 5 ) {
        continue
    }
    if ( value == 8 ) {
        break
    }
}

fun add(left, right) {
    return left + right
}

fun pair() {
    return left, right
}

left, right = pair()

var addOne = fun(value) {
    return value + 1
}
print(addOne(41))

var operation = add
print(operation(20, 22))

class Counter {
    fun init(self, value) {
        self.value = value
    }

    fun add(self, value) {
        self.value = self.value + value
        return self.value
    }
}

class LimitedCounter extends Counter {
    fun add(self, value) {
        return self.value + value
    }
}

var CounterAlias = Counter
var counter = new CounterAlias
counter.init(0)
print(counter.add(2))
```

解析入口：

```cpp
std::unique_ptr<Statement> statement = Parser(source).parse_statement();
StatementList program = Parser(source).parse_program();
```

`parse_statement()` 解析一条完整语句；`parse_program()` 接受换行或 `;` 分隔的多条语句。多个分隔符可以连续出现，因此允许空行、前后换行以及混合使用换行和分号。未闭合的 `()` / `[]` 内，换行不分隔语句；括号外在语法仍需后续内容的位置（如 `=`、二元运算符或逗号之后）也可跨行。表达式已经完整时，换行仍结束当前语句，例如 `var x = 1` 后的换行不会把下一行的 `+2` 接上；`;` 也始终是独立 Token。参数列表目前不允许尾逗号，例如 `f(1,)` 和 `fun f(a,) {}` 均会报错。解析器先根据 `{`、`var`、`class`、`if`、`while`、`for`、`break`、`continue`、`fun`、`return`、`yield` 或 `Id` 分派规则，再在需要表达式的位置调用优先级解析器。`=` 不属于表达式二元运算符，因此当前不能写链式赋值或把赋值放入普通表达式。`print` 只是预定义 global CFunction，语法上是普通标识符；`print(value)` 由 `ExpressionStatement` 和 `CallExpr` 表示。

`if`、每个 `elseif` 的条件都必须使用小括号，分支体必须使用大括号，二者都不能省略。`elseif` 是一个完整关键字，不写成 `else if`，可以连续出现零次或多次；`else` 最多出现一次且必须位于最后。块内语句同样使用换行或 `;` 分隔，允许空块、空行和末尾分隔符。`elseif` / `else` 可以紧跟前一个 `}`，也可以另起一行。最长合法前缀词法规则会自动拆分相邻的独立标点，因此 `fun f(){}`、`value.sub(0)` 等写法不需要额外空格。

`while` 的条件必须使用小括号，循环体必须使用大括号，两者都不能省略。条件在每轮开始前求值；结果为假时结束循环。`continue` 跳过本轮剩余语句并重新求值条件，`break` 直接跳到循环之后。二者可以出现在嵌套的 `if` 中，并始终作用于最近一层 `while` 或 `for`；在循环外使用会产生编译错误。

`for (first[, second, ...] in iteratorExpression) { statements }` 先把 `iteratorExpression` 求值一次，之后每轮无参调用得到的 iterator。iterator 返回零个值时结束循环；返回一个 `null` 是一个真实的迭代元素，不表示结束。非零返回值按位置写入循环变量：返回值过多时丢弃，过少时补 `null`；语言不赋予第一、第二个值“value”或“index”等固定含义，具体含义完全由 iterator 实现决定。`continue` 进入下一次 iterator 调用，`break` 结束最近一层循环。

Function 和 CFunction 可直接作为 iterator。Object 若按“实例 field → 当前 Class field → base Class field”找到 `__iter`，VM 会在进入循环时调用一次 `__iter(object)`；它必须返回 Function、CFunction 或具有 `__call` 的 Object，返回值才是本次循环实际使用的 iterator。该结果不会再次递归查找 `__iter`。Object 没有 `__iter` 时仍可直接充当 iterator，此时自身必须具有 `__call`。`__iter` 和 `__call` 都沿继承链查找，且必须是 Function 或 CFunction；进入循环后会缓存最终 callable，后续每轮不再做字符串哈希查找。循环体中改写 `__iter` / `__call` 只影响以后新进入的 `for`，不改变当前循环。字节码函数使用裸 `return`、CFunction 返回结果数量 `0` 来结束迭代。

标准库 `range(stop)` / `range(start, stop[, step])` 返回符合上述协议的惰性 CFunction。整数区间包含 start、不包含 stop，默认 start 为 0、step 为 1；支持负步长，拒绝零步长及非 Int 参数。步长方向与区间不匹配时为空，int64 边界不会回绕。它是可独立注册的普通 global，不是关键字，也不生成特殊循环字节码；具体接口见[标准库说明](standard-library.md#整数迭代器-range)。

每轮循环变量的绑定独立；同一轮中的闭包共享该绑定并观察本轮修改，结束本轮时关闭捕获的 upvalue，再复用寄存器接收下一次迭代结果。continue、break、return 也执行必要的关闭；未捕获的循环不生成 CloseUpvalues。循环外声明的变量不会因此变成逐轮副本，yield 时当前绑定保持 open。

变量声明和普通变量赋值都支持逗号分隔的名字和值，例如 `var a, b = 1, 2` 和 `a, b = b, a`。右侧表达式严格从左到右完整求值并保存，然后才从左到右写入目标，因此目标和右值变量重合不会提前覆盖。非最后一个右侧表达式各提供一个值；最后一个表达式若是函数或方法调用，则展开以填充尚未赋值的目标。左侧较少时仍会执行所有右侧表达式及其副作用，只丢弃多余结果；左侧较多时用 `null` 补齐。多变量声明在编译时等价于先把所有名字声明并初始化为 `null`，再执行一次多重赋值，因此同一条声明的名字在右侧均已可见。当前多重赋值目标只支持普通变量，成员赋值仍是单独的 `object.name = Exp`。

匿名函数表达式可写成 `fun(parameters) { statements }`，也可用单表达式形式 `fun(parameters) => expression`。单表达式形式还可省略 `fun`，写成 `x => expression`、`(x, y) => expression` 或 `() => expression`；变参可写成 `(...) => expression` 或 `(x, ...) => expression`。例如 `var double = x => x * 2`。箭头形式等价于函数体中只有 `return expression`，仍创建普通 `Function` Value，支持闭包及现有返回值规则；若表达式是直接函数调用，会转发其全部返回值，需要单值时可写 `=> (call())`。只有括号内为合法形参列表且后面紧跟 `=>` 时，括号才表示箭头函数形参；否则仍按普通括号表达式解析。`fun name(parameters) { statements }` 和 `fun name(parameters) => expression` 都是对应匿名函数赋给 `var name` 的语法糖；解析器对两者都生成只含一个名字和一个值的 `VarDeclStatement`，不存在单独的命名函数 AST 节点。声明名字会在初始值编译前进入当前作用域，因此两种写法都支持通过变量名自递归。立即调用箭头函数时可写 `(x => x * 2)(21)`。

函数参数按位置宽松绑定。函数声明的 `arity` 只表示命名形参数量，不再限制调用时的实参数量：实参不足时，未绑定的形参为 `null`；实参过多时，普通函数只通过命名形参访问前面的值，多余实参被忽略。函数体可使用表达式列表返回零个、一个或多个值。裸 `return` 和执行到函数体末尾产生零个返回值，在要求单值或多个值的调用位置会按上述规则补成 `null`。函数调用本身是表达式，也允许单独作为语句使用，此时返回值被忽略。普通单值表达式上下文只取函数的第一个返回值。每段顶层代码也会被编译成 chunk closure，因此顶层 `return` 合法，可把零个、一个或多个结果返回给宿主，后续可用作模块导出值。

`return` 表达式列表末尾的直接调用会展开其全部实际结果，包括零结果：`return f()` 原样转发，`return 1, f()` 先返回 `1` 再转发。非末尾调用只提供第一个值；运算表达式始终是单值，因此 `return f() * 2` 只返回一个值。括号把内部调用强制成单值，`return (f())` 也只返回第一个结果；同一规则适用于声明和赋值右侧的末尾调用。

实参列表末尾的直接调用也会展开全部实际结果，与被调函数是否声明 `...` 无关。例如 `fun pair(a, b) { return a, b }` 调用 `pair(f())` 时，若 `f()` 返回三个值，`pair` 接收前两个；若 `f()` 返回零值，两个形参均补 `null`。`pair(1, f())` 保留前缀实参，`pair(f(), 2)` 中的非末尾调用只贡献第一个值。括号同样强制单值：`pair((f()))` 只从 `f()` 取得第一个结果，零返回值则补为一个 `null`。普通函数、CFunction、成员调用和可调用对象遵守相同规则。

`yield` 是与 `return` 相同值列表形式的语句，可以产出零个、一个或多个值；末尾的 `...` 会展开当前函数的全部变参。区别是 `yield` 不结束函数、不弹出调用帧，也不关闭 open upvalue，而是保存当前 Thread 的完整执行现场并把状态改为 `Suspended`。下一次无参调用该 Thread 的 `run()` 后，从 `yield` 后一条指令继续执行。当前 `yield` 不是表达式，因此恢复参数没有接收位置；向 Suspended Thread 的 `run` 传参会产生运行时错误。编译器允许在任意函数或 chunk 中生成 `yield`，最终若运行在 main thread 上则由 VM 报错。普通 CFunction 的宿主调用帧不能被 VM 保存，因此不能从正在同步回调脚本的 CFunction 内跨帧 yield；这种情况会报告 `cannot yield across a C function call`。`loadfile` 只返回 closure，它的 CFunction 帧在 closure 真正执行前已经返回，所以加载所得 chunk 可以在 worker Thread 中正常 yield。Thread 之间通过 `thread.run` 切换也不受 CFunction 帧限制，因为被运行 Thread 保存的是自己独立的 VM 栈。

变参函数可以只声明 `...`，也可以把它放在固定形参末尾，例如 `fun collect(first, second, ...) { return array.create(first, second, ...) }`。固定形参按顺序绑定，不足补 `null`；超过固定形参的实参由 `...` 接收，未声明 `...` 时丢弃。`...` 只允许出现在当前变参函数或变参方法的函数体内。它是多值表达式：位于实参列表末尾时展开给普通函数、变参函数、CFunction 或 member call；位于声明/赋值右侧末尾时按左侧目标数量提取，不足补 `null`、多余丢弃；位于 `return` 列表末尾时返回全部剩余值。非末尾或普通单值上下文只取第一个值。调用 `fun empty(...) { return ... }` 时若没有实参，`...` 表示零个值，而不是一个 `null`。

函数定义执行后，函数名对应一个普通 `Function` Value，因此可以赋给其他变量再间接调用。当前支持自递归、嵌套函数以及闭包；嵌套函数可以读取和修改任意层祖先函数中的局部变量。名称仍按定义顺序解析，因此尚不支持引用后面才声明的函数或变量。

类定义使用 `class Name { ... }`，单继承写成 `class Child extends Base { ... }`。`extends` 后面当前是一个标识符，按普通名称规则解析，因此父类可以来自 local、upvalue 或 global，但必须先于子类定义；执行类定义时若该值不是 Class 会产生运行时错误。每个 Class 最多保存一个直接 `base`，不支持多个基类，也就不存在菱形继承。运行时还会拒绝通过宿主 API 构造直接或间接继承环。类体只声明 `fun` 方法，不声明字段，也不允许普通执行语句。定义语句产生一个普通、可赋值的 Class Value，因此可以写 `var Alias = Name`，再用 `new Alias` 创建 Object。

`new` 得到的 Object 起初没有任何字段。执行 `object.name = value` 时，字段不存在就动态添加，已经存在就覆盖；不同 Object 的字段表彼此独立。运行时不限制字段集合，类似 Python `__slots__` 的固定布局约束以后交给 lint 或静态分析实现，不进入当前运行时语义。字段可以与 Class method 同名，并优先于 method，因此赋值后会遮蔽该对象上的同名 method。

Object 保存自己的 fields，并保留其最具体的 Class；fields 和 methods 都使用运行时 `ValueMap`，methods 只保存在定义它的 Class 上，不复制到子类。方法按“当前 Class → 直接 base → 更高 base”的顺序查找，因此子类同名方法覆盖父类方法，未覆盖的方法由子类 Object 直接继承。固定参数 method 必须显式声明至少一个形参，第一个形参就是 receiver，名称不受限制；例如 `fun add(self, value)`。`object.add(value)` 动态分派后由 VM 自动形成参数序列 `[object, value]`，所以函数体中的 `self` 是实际的子类 Object。方法体与普通函数体使用完全相同的局部变量、arity、闭包捕获和编译规则，没有内建的 `this` 名称。

变参 method 可以写成 `fun method(...)`，此时 `...` 的第一个值是 VM 注入的 receiver；例如 `object.method(1, 2)` 使 `var self, first, second = ...` 分别得到 `object`、`1`、`2`。也可以写成 `fun method(self, first, ...)`，这时 receiver 和第一个显式实参分别绑定到 `self`、`first`，`...` 只接收其余实参。`...` 本身视为 method 的 receiver 参数，因此只有 `...` 的 method 也满足 receiver 要求。

Class 值可以按名称读取 method Closure。`Base.method` 得到普通 Function，`Base.method(object, arguments)` 不会再次注入 receiver；它和动态调用 `object.method(arguments)` 进入函数后的参数布局完全相同。这样可以明确调用某一祖先实现，也可以先把 method 赋给变量再调用。Class 上的 method 查找同样沿继承链进行，例如 `Child.method` 可以取得最近祖先提供的实现。当前不实现 `super`；若要调用指定基类实现，基类名必须按普通词法规则在当前作用域可见。继承链只保存 ClassObject 指针，不会把所有祖先类名隐式注入派生类或模块的名称空间；未来跨模块代码需要显式导入对应类名。

调用对象字段前，VM 会先沿完整继承链检查是否存在同名 Class method。若存在，该字段就是对象级 method override，优先于 Class 链并在调用时注入 Object；否则它是普通 callback，只接收括号内的显式参数。这使 `object.method = replacement` 可以只覆盖一个 Object 的继承方法，同时保留 `object.callback = callback` 的普通函数语义。覆盖方法的闭包需要把 receiver 声明为自己的第一个形参，例如 `fun replacement(self, value) { ... }`。字段也可以保存带 `__call` 的对象；作为普通 callback 时，`__call` 接收 callable 对象自身和显式参数；覆盖 method 时，在两者之间再传入 method receiver。不可调用字段即使与继承方法同名也会遮蔽它，并在调用时报告“成员不可调用”。Class 静态字段和 `__get` 返回值同样支持 callable 对象，不额外注入 Class 或被访问对象。脚本成员调用与 C++ `Runtime::call_member` 共用这套解析规则。

Object 可以通过名为 `__call` 的字段变成可调用值。执行 `object(arguments)` 时，VM 先查对象自身的 `fields["__call"]`，再按“当前 Class → base”顺序查找 Class fields；不查询 Class methods。命中的值必须是 Function 或 CFunction，VM 自动形成 `[object, argument1, ...]` 参数序列，因此 `__call` 的第一个固定形参是 receiver，变参版本的第一个 `...` 值也是 receiver。对象自己的同名字段会遮蔽 Class field，即使它不是函数也不会继续向父类回退，而是报告运行时错误。该协议沿用普通调用的固定参数补齐、变参展开和多返回值规则，也适用于 C++ embedding API 发起的调用。

Object 的比较支持 `__eq` 和 `__cmp` 两个二元元方法。`==` 调用 `__eq(left, right)`，`!=` 对其布尔结果取反；`<`、`<=`、`>`、`>=` 都调用 `__cmp(left, right)`，分别检查返回值是否小于零、小于等于零、大于零、大于等于零。`__cmp` 必须返回 Int，但不必恰好是 -1、0、1；只读取第一个返回值，零返回值或非 Int 都会报错。比较始终保留源代码中的 `left, right` 参数顺序，不因 `>` 或 `>=` 而交换。VM 先查左侧 Object，再查右侧 Object；Class 实例先查实例 field，再沿“当前 Class → base”查 Class field，纯字段对象只查自身 field，均不查询 methods。找到的 field 必须是 Function 或 CFunction。`__eq` 的返回值按普通布尔转换规则得到 Bool；找不到它时使用内建相等规则。数字和字符串的顺序比较保留内建快路径；其他值找不到 `__cmp` 时不可排序。只有至少一个操作数为 ObjectInstance 或纯字段对象时才可能命中元方法；元方法同步执行，不能 `yield`。`__eq` 与 `__cmp` 独立，若类型同时定义二者，宜保持 `__cmp` 返回零与 `__eq` 返回 true 一致。此处为未来的三路比较运算符预留三态结果，当前尚无对应语法。

Object 的 `+`、`-`、`*`、`/`、`//`、`%` 运算分别支持 `__add`、`__sub`、`__mul`、`__div`、`__idiv`、`__mod` 二元元方法。两个操作数都是数字时直接执行内建算术，不查元方法；否则只要至少一边是 ObjectInstance 或纯字段对象，VM 就先查左对象、再查右对象；Class 实例按“实例 field → 当前 Class field → base Class field”查找，纯字段对象只查自身 field，均不查询 methods。元方法按原顺序接收 `left, right`，右对象提供元方法时也不会交换参数。因此右侧 Vector 可以用 `__mul(scalar, vector)` 实现 `scalar * vector`，但同一个查找规则不会让 `scalar / vector` 自动变成 `vector / scalar`。多个返回值只取第一个，零返回值产生 `null`；未找到元方法则回退到原有的数字类型检查。算术元方法同步执行，不能 `yield`。

二元位运算 `&`、`|`、`~`、`<<`、`>>` 分别支持 `__band`、`__bor`、`__bxor`、`__shl`、`__shr`，沿用算术元方法的左右对象查找顺序和原始参数顺序；两个操作数都是 Int 时直接执行内建位运算。一元 `+`、`-`、`~`、`!` 分别支持 `__pos`、`__neg`、`__bnot`、`__not`，只在操作数是 ObjectInstance 或纯字段对象时查找。前三者直接采用元方法的第一个返回值；`__not` 的第一个返回值还会按普通布尔转换规则规范化为 Bool。没有对应元方法时回退到原有的一元类型检查和对象真值规则。位运算与一元元方法同样不能 `yield`。

当前元方法名称与普通成员名称一样使用 `StringValue`，并直接通过运行时 `ValueMap` 查找；运行时只维护 32 位的“自身缺失”缓存，不维护整数槽或已命中函数地址缓存。将已知名称转换为整数枚举、再用按枚举排序的稀疏数组进行二分查找，只作为低优先级性能优化保留，不属于元方法语义的一部分。

语言不计划增加独立的构造函数语法。`new ClassVariable` 后没有参数和括号，也不会自动调用名为 `init` 的方法；需要初始化时，用户显式执行 `object.init(arguments)`。未来如果确实需要让 `new` 自动执行初始化逻辑，应把它设计成普通元方法分派，因此构造行为只是元方法协议的一种应用，不成为另一套特殊规则。Class method 使用与普通函数相同的 `ClosureObject`，因此可以捕获类定义外围的局部变量；对象自身的持久状态通常保存在 receiver 的动态字段中。同类方法之间通过 `self.otherMethod()` 调用。方法内部显式定义的普通嵌套函数也可以按普通闭包规则捕获 receiver 参数、其他参数和方法局部变量。

变量声明必须提供初始值。解析器只建立 AST；重复声明和未声明变量由编译阶段检查，赋值类型检查尚未实现。

chunk 和每个函数各自具有根词法作用域；函数参数与函数体最外层声明处于同一作用域。独立的 `{ statements }` 块、每个 `if`、`elseif`、`else` 分支和 `while` 循环体都建立块级作用域。`for` 为 iterator 快照建立跨整个循环的作用域，为循环变量建立每轮结束时关闭的迭代作用域，循环体再建立内层块作用域；循环变量在 iterator 表达式中不可见，也不会泄漏到循环之后。所有作用域只禁止同一块内重复声明，内层声明可以遮蔽外层同名变量，离开块后恢复外层绑定。名字始终按最内层 local、逐层外部 local/upvalue、VM global 的顺序解析，块内声明在块外不可见。

## 11. AST

当前 AST 节点分为：

```text
Expr
├── LiteralExpr  原始常量对应的 C++ 值
├── IdentifierExpr 变量名
├── VarargsExpr   当前变参函数的 `...`
├── NewExpr      保存 Class Value 的变量名
├── FunctionExpr 形参数组 + 变参标记 + 函数体
├── UnaryExpr    运算符 + 一个操作数
├── BinaryExpr   运算符 + 左右操作数
├── MemberExpr   接收表达式 + 成员名
├── IndexExpr    接收表达式 + 动态 key 表达式
└── CallExpr     被调用表达式 + 实参数组

Statement
├── VarDeclStatement    变量名数组 + 初始值表达式数组
├── AssignStatement     变量名数组 + 右值表达式数组
├── MemberAssignStatement 接收表达式 + 字段名 + 右值表达式
├── IndexAssignStatement  接收表达式 + 动态 key 表达式 + 右值表达式
├── BlockStatement      块内语句列表
├── IfStatement         一个或多个条件分支 + 可选 else 分支
├── WhileStatement      条件表达式 + 循环体语句列表
├── ForStatement        循环变量名数组 + iterator 表达式 + 循环体
├── BreakStatement      结束最近一层循环
├── ContinueStatement   继续最近一层循环的下一轮
├── ClassDefinitionStatement 类名 + 可选父类名 + 方法数组
├── ReturnStatement     可选返回值表达式
├── YieldStatement      可选产出值表达式
└── ExpressionStatement 单独执行的调用表达式
```

`IfStatement` 的每个 `IfBranch` 保存条件表达式和 `StatementList`，`else` 使用不带条件的可选语句列表。分支体中的语句可以继续包含 `IfStatement`，因此支持嵌套条件语句。

`WhileStatement` 保存条件表达式和一个 `StatementList`。`ForStatement` 保存可变数量的循环变量名、一个 iterator 表达式和循环体，不在 AST 中区分 value/index 角色。`BreakStatement` 与 `ContinueStatement` 不保存额外数据；它们所属的循环由编译器遍历 AST 时维护的循环上下文栈决定。

`MemberExpr` 保存任意接收表达式和成员名；`CallExpr` 的被调用者本身也是 `Expr`，因此普通调用和成员方法调用共用同一种后缀语法。`NewExpr` 只保存一个类值变量名。`VarargsExpr` 不保存名称，其可用性由编译器按当前函数上下文检查：未声明 `...` 的函数中不可使用，声明了 `...` 的函数和顶层 chunk 中可以使用。`FunctionExpr` 保存形参名称、变参标记和函数体，命名函数语法糖使用普通 `VarDeclStatement` 保存名称；`ClassDefinitionStatement` 保存可选父类名和 `ClassMethod` 数组，每个 method 也有独立的变参标记。重复参数、重复方法等语义错误由编译器检查。

解析器只建立 AST，不执行类型检查或算术计算。因此类似 `'a' * false` 当前可以形成 AST，是否合法应由后续语义分析阶段判断。

## 12. AST 到 VM 字节码

`src/alang/compiler.h` 中的 `Compiler` 把每段顶层代码编译成独立、无命名形参的变参 chunk closure。每次编译创建一个独立的 GC `CompiledUnit`，并把引用该单元根函数的 closure 压到 VM 栈顶，不会自动执行：

```cpp
VM vm;
Compiler compiler(vm);
const int chunk = compiler.compile(program); // stack[chunk] 是 Function
vm.call(chunk, argument_count);              // 参数紧跟 closure，通过 ... 读取
```

顶层变量映射到 chunk 调用帧的 local 槽，表达式中间值使用后续 local 槽。`0..65535` 范围内的整数 Literal 直接生成 `LoadInt A,Bx`，不写入或读取常量池；源码中的负数由单目负号和正整数 Literal 组成。算术、比较和位运算仍读取普通寄存器操作数，整数 Literal 先由 `LoadInt` 写入寄存器，不为各运算维护独立的立即数快速指令。其他 Literal 进入当前函数自己的常量池。变量读取可以复用变量槽，表达式也可以直接生成到调用参数、返回值或最终赋值目标。每个函数编译上下文分别维护持久 local 顶部和当前临时顶部：具名 local 活到所在 scope 结束，临时值按表达式或语句生命周期回收。同一函数内类型和值均相同的常量复用同一个常量池索引；字符串按内容查找，只有首次出现时才创建短字符串值或 GC `StringObject`。成员名和 global 名也复用当前函数的普通字符串常量，不再维护独立的 member site 或 global 引用表。chunk 返回时顶层 local 与普通函数 local 一样被释放，只有显式返回值或被逃逸闭包捕获的值继续存活。输出不再有专用 AST 或 VM 指令；不接收结果的 `print(value)` 与其他调用语句一样生成 `GetGlobalConst`、`CallValue` 和 `AdjustResults(0)`。

`Compiler` 可以复用：每次 `compile` 都建立新的根词法作用域和 `CompiledUnit`，并返回新 closure 的绝对栈位置。一个单元保存该 chunk 的函数原型和 Class 原型；每个函数原型再保存自己的字节码及局部索引表。编译与调用相互独立，closure 可以暂留在栈上或复制给其他变量，以后再执行。多个尚未调用的 chunk 可以同时留在栈上；`VM::call(function_slot, argument_count)` 可调用任意绝对栈位置，参数紧跟函数，但调用区间不必位于栈顶。调用完成后目标和参数被实际返回值替换，其后的其他值保持原有顺序。chunk 的 `arity` 为零且 `variadic` 为真，所以没有命名形参，全部实际参数通过顶层 `...` 读取；顶层 `return` 可以像普通函数一样返回一个或多个结果。

每个 VM 的默认调用深度上限为 `1024`，由 `VM::set_call_depth_limit(limit)` 调整，`VM::call_depth_limit()` 查询；`limit` 必须在 `1..INT_MAX` 内。上限对该 VM 的所有 Thread 生效，但每个 Thread 独立计数。chunk、普通脚本函数和 CFunction 的帧都计入深度；入帧前若已有 `limit` 个帧，就产生带调用栈的运行时错误 `call stack overflow (limit N)`，可由 `call(...)` 捕获。该限制约束 VM 调用帧，不代替宿主 C++ 线程栈的限制。

`CompiledUnit` 是 GC Object。字节码 `ClosureObject` 直接保存单元指针和函数原型索引；编译期间的临时 root，以及栈、线程入口或其他 GC 对象持有的 closure 会保活单元。Class method、Object、global、字段、upvalue 或栈若让代码继续可达，实际都是先持有 closure，再由 closure 间接持有单元；没有方法 closure 的 Class/Object 不需要单独保存单元。函数原型中的常量也接受任意 `Value`，因此其中若保存 closure，同样会沿 closure 继续追踪另一个单元。VM 同时缓存当前 `FunctionPrototype*`，只在进入函数、返回或错误展开切换执行上下文时更新；分派循环不在每条字节码前重复比较单元与函数索引。

VM 还持有独立于任何 chunk 的 `globals` 表，键为名字，值为任意 `Value`。标识符由编译器按 `local -> upvalue -> global` 的顺序解析；解析器只负责生成标识符 AST。静态名字读取生成 `GetGlobalConst`，由常量池中的字符串查找 VM 表中的当前值，而不是把编译时的 global 值复制为常量；通用 `GetGlobal` 则从寄存器读取动态名字。显式 `var name = value` 总是在当前词法作用域声明并遮蔽同名 global；普通赋值若解析到 global 则产生编译错误，语言目前不提供隐式或显式的 global 写入语法。找不到这三类名字也会产生编译错误。

加载与执行分为两层。`VM::loadstring(source, source_name)` 和 `VM::loadfile(filename)` 都只编译并把 chunk closure 压到当前 Thread 的栈中，不自动调用；`loadfile` 按宿主进程当前工作目录读取相对路径，并把规范化的绝对文件路径记录为 source name。`loadstring` 省略 `source_name` 时，VM 按加载顺序生成 `<dostring:1>`、`<dostring:2>` 等唯一临时名。裸 `VM` 向脚本提供 global CFunction `loadfile(filename)`，其结果同样只是普通 chunk closure；脚本可以保存它、传递它，或随后用 `chunk(arguments...)` 把实参交给顶层 `...`。另一个 global CFunction `import(path)` 则按普通 chunk 加载并执行文件，原样返回其零个或多个结果，并以规范化绝对路径在当前 VM 中缓存整组结果；零返回值也会缓存，重复导入不会再次执行副作用。普通相对名称按调用脚本目录、宿主配置目录、可执行文件旁的标准 `modules` 目录依次查找，不隐式搜索 cwd。`import` 不是关键字，不改变编译逻辑；循环导入报错，失败不缓存，详见[模块设计](module-design.md)。脚本 global 不提供 `dofile` 或 `dostring`。

需要“加载并立即执行”的 C++ 便利操作由 AUX 层的 `alang::aux::dostring(vm, source)` 和 `alang::aux::dofile(vm, filename)` 提供；二者分别调用对应的 VM load API，再通过普通 `VM::call` 执行 chunk，实际返回值留在当前 Thread 栈上。每次加载拥有独立的 `CompiledUnit` 和 chunk local，只与当前 VM 共享 globals；执行完毕后若没有返回的 closure、Class method 或其他可达值间接引用该单元，下一次 GC 会自动回收整份代码和元数据。

源码位置沿 `Token -> AST -> Compiler -> VM` 传递。AST 的表达式、语句和 Class method 保存起始行列；`CompiledUnit::source_name` 保存一次文件名或虚拟来源名，每个 `FunctionPrototype` 保存诊断名称，`FunctionPrototype::lines` 则与其 `code` 一一对应，`lines[pc]` 是该字节码的源码行。单变量声明右侧直接出现的函数使用变量名作为诊断名称，因此 `fun leaf() {}` 与等价的 `var leaf = fun() {}` 都显示为 `leaf`；Class method 使用 `ClassName.methodName`，其他匿名函数显示其匿名原型编号。真实文件 chunk 使用规范化的绝对文件路径，CLI `-c` 和未显式命名的 `VM::loadstring` 使用上述递增临时名。字节码反汇编会同时输出 source name、函数诊断名称和每条指令的行号。

每个 `FunctionPrototype` 还保存具名 local 的调试元数据：名称、物理 slot、半开 PC 存活区间 `[start_pc, end_pc)` 和词法 scope 深度。参数从函数入口生效；普通 `var`、`for` 变量和 Class 名称从声明完成后生效；离开 scope 时结束。编译器隐藏的 iterator、调用结果区和表达式临时槽不进入该表，因此兄弟 scope 即使复用同一物理 slot，也能按当前 PC 恢复正确的变量身份。`CompiledUnit::trace()` 会标记长 local 名称对应的 GC String。

核心只读接口 `get_debug_frame(thread, level, view)` 按字节码调用帧取回 `DebugFrameView`；CFunction 帧不计入 level，因此从 C++ 外部查看时 level 0 是当前字节码帧，从 `debug.getlocal` 或 `debug.getupvalue` 内部查看时 level 0 仍是调用它的脚本帧。View 提供 closure、CompiledUnit、FunctionPrototype、PC、FP，以及 local/upvalue 的名称和值。每个 upvalue 描述符保存编译时解析到的名称，读取时按 closure 当前持有的 `UpvalueObject` 访问，因此 open、closed 和多级转发状态共用同一接口。脚本侧调试能力统一放在冻结的 `debug` 对象下：`debug.getlocal(level, index)` 和 `debug.getupvalue(level, index)` 都使用从 0 开始的 level 和 index，成功返回 `name, value`；帧或对应变量不存在时零返回值，普通赋值接收会依照多返回值规则补为 null。当前接口只读，不允许修改 local 或 upvalue。

`Debugger::read(string&)` 和 `Debugger::write(string_view)` 是公开的 C++ 交互接口，分别使用构造 `Debugger` 时传入的 input 和 output。`read` 读取任意长度的一行并去掉 CRLF/LF，以 `Debugger::ReadResult` 区分成功、EOF 和错误；`write` 原样写入、不追加换行，并立即 flush。内置命令循环也通过这两个方法交互，所以宿主既能直接使用标准调试器，也能围绕同一个对象实现额外的交互逻辑；方法只借用而不拥有或关闭标准 C 流。脚本 global `debug` 仍只提供调用帧检查能力，不提供 read/write。

宿主侧 `Debugger` 通过 Thread 的可空取指 hook 实现源码断点和单步，不改变 `ThreadState`，也不把调试暂停伪装成 `yield`。CLI 使用 `-d` 启用调试器并在入口第一条源码指令执行前暂停；随后在命中“source name + line”的断点或完成单步计划时暂停。同一源码行连续对应多条字节码时只停一次，循环或跳转重新进入该行时可以再次命中。暂停位置同时显示函数名、源码行和函数内 PC。

交互命令为：`print name`/`p name` 按最内层 local、upvalue、global 的顺序读取变量；不带名称的 `print`/`p` 列出当前帧 local 和 upvalue；`break line`/`b line` 切换当前 source 的行断点；`break source:line` 可指定其他 source；不带参数的 `break`/`b` 列出现有断点；`continue`/`c` 恢复执行；`next`/`n` 执行到当前字节码帧的下一源码行并越过函数调用；`stepi`/`si` 精确执行一条字节码；`step`/`s` 在当前行发生脚本函数调用时进入被调函数，否则停在下一源码行；`finish`/`f`（也接受 `out`/`o`）执行到当前脚本函数返回调用方。CFunction 不作为可进入的脚本帧；其间若同步调用脚本函数，`step` 仍可按新增的字节码调用深度进入。单步途中命中断点时断点优先，并结束当前单步计划。当前仍不求值任意脚本表达式，也不支持修改变量或调用栈选帧。

运行时失败统一保存为内置 `error` Class 的 `ErrorObject`，而不是把字符串压回值栈。对象的 `message` 字段只含原始消息，内部 `frames` 保存从出错帧到最外层调用者的稳定结构化快照；`trace()` 按需返回 `source:line: message` 与 `stack traceback` 组成的完整字符串。chunk 显示为 `in chunk`，命名函数显示为 `in function 'name'`，CFunction 边界显示为 `[C]: in cfunction@0x...`。调用栈在错误展开前复制，因此 worker Thread 进入 `Dead` 并清空执行栈后仍可读取 Error；没有源码元数据的宿主手写字节码只输出原始消息。`error.raise(message)` 是普通静态 CFunction，接受 String 并立即创建 Error、捕获当前调用栈、终止调用链；它也可以重新抛出已有 Error，此时若 Error 已有 frames 就保留最初现场。`raise` 不是关键字，不存在专用 AST 或字节码。

global `call(function, arguments...)` 提供脚本侧保护调用。成功时原样保留被调函数的零个、一个或多个实际返回值；失败时只展开被调函数及其内部调用帧，关闭这些帧的 open upvalue，清除 Thread 的待传播错误，然后只返回一个 `ErrorObject`，调用 `call` 的脚本帧继续执行。目标缺失、不可调用或 `__call` 分派失败同样作为受保护错误返回。接收方用 `result is error` 判断失败；零返回值在普通单变量接收位置会按既有规则补成 `null`。因此，通过 `call` 成功返回的第一个值不应是 Error，否则接收方无法把它与调用失败区分。它适合在没有结构化异常语法时执行清理，例如在失败分支中保存 Error、显式关闭文件，再用 `error.raise(errorObject)` 保留原始现场重新抛出。当前尚无 `try/catch/finally`；`call` 只捕获 VM 运行错误，不吞掉宿主 C++ 异常。列、完整 source span 和 CFunction 的注册名称仍留待后续诊断模型实现。

global `type(value)` 返回描述该值运行时类型的 Class，而不是字符串。VM 默认暴露基本类型 Class `bool`、`int`、`float`、`function`、`cfunction`、`string`、`object` 和 `class_t`；短字符串与堆字符串都返回同一个由 `register_string` 注册的 `string` Class，CFunction 的 `cfunction` Class 继承 `function`，Class 值自身的类型是 `class_t`。ObjectInstance 返回它实际持有的 Class，因此 `type(new Child) == Child`；`error`、`thread` 和内置的 `array` 等原生 Object 也自然返回各自注册的 Class。纯字段对象没有负责 method 分派的 Class，但 `type(value)` 返回内建的类型描述 `object`。在 `is` 判断中，`object` 是所有动态对象值的共同类别：纯字段对象、脚本 Class 实例和原生 Object 实例都满足 `value is object`，但 Class 值本身和 String 等基础值不满足。这不改变实际 Class 的继承链，`Child.inherits(object)` 只有在显式继承时才成立。Null 对应一个内部 `null_t` Class，但该名字不放入 globals；`type(null)` 仍可取得这个 Class，用 `== null` 通常更直接。

`int.from(value)` 和 `float.from(value)` 是基本类型 Class 的静态转换函数，各接收一个 Int、Float 或 String。传入目标数值类型时原样返回；Int 转 Float 使用宿主 `double`，大整数可能损失精度；Float 转 Int 直接使用 C++ `static_cast<int64_t>`，有效范围内向零截断，NaN、无穷和范围外输入属于 C++ 未定义行为。String 转换分别调用 C++ `std::stoll` / `std::stod`，沿用宿主解析规则；解析失败或超范围时报运行时错误。这里不额外验证整个字符串是否被消费，因此合法数字后的尾随字符会被忽略。Bool 等其他类型不做隐式转换。这两个 Class 仍被冻结且不可 `new`。

标准库 `src/stdlib/math.h` 提供独立的 `register_math(vm)`，并由 `register_standard_library(vm)` 一并加载冻结且不可 `new` 的 `math` 静态入口。常量包括 `math.pi`、`math.e`、`math.tau`、`math.inf` 和 `math.nan`。一元浮点函数包括 `acos/asin/atan`、`acosh/asinh/atanh`、`cos/sin/tan`、`cosh/sinh/tanh`、`exp/exp2/expm1`、`log/log10/log2/log1p`、`sqrt/cbrt`、`ceil/floor/trunc/round/nearbyint/rint`、`erf/erfc`、`tgamma/lgamma`、`logb` 和 `fabs`；二元浮点函数包括 `atan2`、`pow`、`hypot`、`fmod`、`remainder`、`copysign`、`nextafter`、`fdim`、`fmin/fmax`，并提供较短的 `min/max` 别名。`fma(a, b, c)` 和 `clamp(value, lower, upper)` 接收三个数值。

上述浮点函数接受 Int 或 Float，先转换成宿主 `double` 并返回 Float。`math.abs` 是例外：Int 输入通常保留 Int，Float 输入返回 Float。`isfinite/isinf/isnan/isnormal/signbit` 返回 Bool；`ilogb` 返回 Int。`frexp(value)` 返回 `fraction, exponent`，`modf(value)` 返回 `fractional, integral`；`ldexp(value, exponent)` 和 `scalbn(value, exponent)` 要求 exponent 是宿主 `int` 范围内的 alang Int。参数数量、参数类型和非法的 `clamp` 边界会产生 VM 运行时错误；数学定义域和浮点范围则沿用 C `<cmath>`，例如 `sqrt(-1)` 返回 NaN、溢出的 `exp` 返回 Infinity，不检查 `errno`，也不把它们转换成 Error。

随机接口为 `math.seed([seed])`、`math.random()` 和 `math.random_int(min, max)`。省略 seed 时用 `std::random_device` 重新播种，显式 seed 必须是 Int；`random()` 返回 `[0, 1)` 的 Float，`random_int` 返回闭区间 `[min, max]` 内的 Int。每个注册了 math 的 VM 都持有独立 `mt19937_64` 状态，不使用进程级 `rand/srand`，因此 VM 之间不会互相推进序列；同一运行库内用相同 seed 和相同调用顺序可重现结果，但不把不同 C++ 标准库版本之间的精确序列作为脚本兼容性承诺。

标准库 `src/stdlib/time.h` 提供独立的 `register_time(vm)`，并由 `register_standard_library(vm)` 加载冻结且不可 `new` 的 `time` 静态入口。`time.now()` 返回从 Unix epoch（1970-01-01 00:00:00 UTC）到当前墙上时间的 Float 秒数，并保留宿主时钟提供的亚秒精度。Unix 时间戳描述的是绝对时刻，本身不携带时区；墙上时钟可能受系统校时影响，不能用于可靠的耗时测量。

`time.local([seconds])` 按宿主当前本地时区和夏令时规则转换时间戳，`time.gmt([seconds])` 按 UTC 转换；显式参数接受 Int 或有限 Float，省略时使用当前时间。二者返回冻结的原生 `time` 实例，因此可用 `value is time` 判断类型；global `time` 同时承担不可 `new` 的类型与静态库入口。实例字段为 `year`、`month`、`day`、`hour`、`minute`、`second`、`weekday`、`yearday`、`is_dst` 和 `utc_offset`。`month` 为 1..12，`weekday` 沿用 C `tm` 的周日为 0，`yearday` 为从 0 开始的年内日序；`is_dst` 表示本地转换结果是否处于夏令时，GMT 结果通常为 false。对象内部保留包括 Float 小数部分在内的原始 timestamp，但日历字段仍只精确到整秒；负数 Float 时间戳向下取整到所属的 Unix 秒。

`time.format(value, pattern)` 要求 value 为 `time` 实例，并用宿主 C `strftime` 处理 pattern，例如 `time.format(time.gmt(0), '%Y-%m-%d %H:%M:%S')` 返回 `1970-01-01 00:00:00`。支持的转换符、文字名称和本地化结果由宿主 C 运行库与当前 locale 决定；GMT 结构只改变日历数值，不强制 locale 为英文。格式字符串中的 `%%` 输出字面 `%`。时间戳超出 `time_t`／宿主日历转换范围、参数类型错误、内含空字节的 pattern，以及无法在限制内生成的格式化结果都会产生 VM 运行时错误。

`value.utc_offset` 是创建日历结构时保存的 Int 字段，表示该结构相对 GMT 的整秒数。`time.gmt(...)` 创建的对象保存 `0`；`time.local(...)` 创建对象时按照原始 timestamp 对应的宿主时区规则计算，因此会反映该时刻适用的夏令时，后续读取不再重新查询时区规则。`time` 实例不重载减法；需要计算绝对时间差时，应直接对 Unix 时间戳数值做减法。

标准库 `src/stdlib/os.h` 提供独立的 `register_os(vm)`，并由 `register_standard_library(vm)` 加载冻结且不可 `new` 的 `os` 静态入口。`os.exit([code])` 立即通过宿主 C `exit` 结束整个进程，省略 code 时使用 0；它不会只终止当前 VM 或 Thread。`os.exec(command)` 把完整 String 交给宿主 `system` 命令处理器并返回 Int 退出状态；POSIX 上把正常退出和信号终止分别规范化为退出码和 `128 + signal`，Windows 使用命令处理器返回值。该接口不做参数引用或转义，调用者构造含不可信内容的命令会产生 shell 注入风险。`os.getenv(name)` 只读进程环境变量，存在时返回 String，不存在时返回 null；当前不提供修改环境变量的脚本接口。`os.cwd()` 返回进程当前工作目录。以上状态均属于宿主进程而非单个 VM。

文件系统接口暂时也位于 `os`。`os.exists(path)` 返回 Bool；`os.stat(path)` 跟随符号链接并返回冻结对象，其 `isfile()` 和 `isdir()` 分别判断普通文件与目录，`size` 对普通文件为字节数 Int，对其他类型为 null，不存在或检查失败时报错。`os.listdir(path)` 返回逐次产生目录直属成员名称的 CFunction iterator，名称按 UTF-8 字节顺序排序，不依赖 Array；可直接用于 `for (name in os.listdir(path))`，需要收集时也可显式传给 `array.from`。`os.mkdir(path)` 只创建一级目录，不递归创建父目录，并返回是否实际创建；`os.remove(path)` 只删除文件或空目录，并返回是否实际删除；`os.rename(source, destination)` 使用宿主文件系统的覆盖和跨卷语义，成功时无返回值。所有路径输入拒绝内含空字节的 String，具体权限、符号链接和错误行为仍由宿主文件系统决定。

纯路径接口不访问文件系统：`os.base(path)` 返回最后一个路径组件并保留扩展名，`os.dir(path)` 返回父路径，`os.ext(path)` 返回包含前导点的最后一个扩展名，`os.join(parts...)` 使用宿主首选分隔符连接至少一个 String，`os.separator` 是该分隔符的单字符 String。实现使用 C++17 `std::filesystem` 的 UTF-8 路径转换；返回值保持宿主路径风格，不额外做绝对化或词法规范化。

核心 `ValueType` 不包含专门的 Bytes 类型。可变字节缓冲区像 Array 一样由标准库实现为原生 Object 并显式注册；GC、成员分派和脚本类型判断复用普通 Object 机制，不要求修改 Value 布局或 VM 指令。

标准库 `src/stdlib/bytes.h` 实现原生 Class `bytes`，由 `register_bytes(vm)` 单独注册，也包含在 `register_standard_library(vm)` 中。`bytes.create([size [, endian]])` 创建指定长度的零填充可变缓冲区；省略 size 时创建空缓冲区，省略 endian 时采用当前宿主机端序。`bytes.from_string(value [, endian])` 按 String 的原始字节复制，并为结果指定端序；`bytes.from_hex(value [, endian])` 把可选 `0x`／`0X` 前缀之后的十六进制字符每两位转换成一个原始字节，前缀也可以完全省略，正文长度必须为偶数且不接受分隔符。这两个转换接口省略 endian 时也采用宿主机端序。实例的 `to_string()` 再按原始字节生成 String。`size()` 查询长度，`endian()` 返回该实例创建时固定的端序常量，`resize(size)` 用零填充扩大或截断缓冲区，`clear()` 清空缓冲区。Bytes 是普通 GC Object，不是新的 `ValueType`，所以 `value is bytes` 使用现有 Class 类型判断，变量复制仍共享同一个可变实例；`new bytes` 被禁止。

定长数值接口是 `read_i8/u8/i16/u16/i32/u32/i64/f32/f64(offset)` 与对应的 `write_xxx(offset, value)`。offset 从 0 开始，读写必须完整落在现有缓冲区内，不自动扩容；越界、类型错误和整数超出目标宽度都会产生运行时错误。端序是 Bytes 实例的固定成员，在 `create`、`from_string` 或 `from_hex` 时用 `bytes.little_endian` 或 `bytes.big_endian` 选择，此后该实例的所有多字节读写都采用同一端序，不逐次传参。`bytes.native_endian` 表示当前宿主机端序，也是省略 endian 时的默认值；运行库比较实例端序与宿主端序并自动转换，因此显式指定格式端序时，脚本行为不依赖 CPU 端序。`f32` 和 `f64` 使用 IEEE-754 binary32/binary64 位表示。

alang 的 Int 是有符号 64 位，因此 `bytes` 提供 `i64` 而不提供 `u64` 读写接口；`u8/u16/u32` 都能完整表示。需要处理 64 位无符号原始位模式时，可用较窄的读写接口分段操作；若以后加入无符号整数或大整数，再考虑提供 `u64`。

标准库 `src/stdlib/io.h` 实现静态入口 `io` 和不可直接 `new` 的原生 Class `io.file`。`register_io(vm)` 会确保先注册其依赖的 `bytes`；`register_standard_library(vm)` 也按 `bytes`、`io` 的顺序加载。底层只使用标准 C `FILE*` API，不使用 C++ iostream，也不在 I/O 层解释端序。

`io.open(path, mode)` 打开文件，mode 直接采用标准 C `fopen` 形式，支持 `r/w/a`、可选 `+` 和可选 `b` 的标准组合。返回的 `io.file` 提供 `read(size)`、`write(value)`、`seek(offset [, origin])`、`tell()`、`flush()`、`close()`、`eof()`、`error()` 和 `clearerr()`。`read` 最多读取 size 个字节并返回 Bytes；EOF 不是运行时错误，返回值可以短于请求长度，后续可用 `eof()` 检查。`write` 接受 String 或 Bytes，保持原始字节不变并返回写入数量。I/O 层只搬运原始字节，既不读取也不设置端序策略；返回对象沿用 Bytes 自己的默认设置。`seek` 默认相对文件开头，显式 origin 使用 `io.seek_set`、`io.seek_cur` 或 `io.seek_end`；其范围沿用标准 C `long` 和 `fseek`。脚本应显式 `close()` 自己打开的文件，GC 析构仅作为遗漏关闭时的兜底。

`io.stdin`、`io.stdout`、`io.stderr` 是 VM 当前标准 `FILE*` 的借用包装，不能由脚本关闭。宿主可通过 `VM::set_input`、`set_output` 和 `set_error_output` 注入其他非空 `FILE*`，所有权仍属于宿主；内置 `print` 与 `io.stdout` 始终写入 VM 当前的 output。文件名、mode 和错误信息使用宿主 C 运行库语义，因此该最小版本暂不额外提供路径编码转换或大文件定位扩展。

`value is Type` 是与比较运算符同优先级的二元运算，右操作数必须求值得到 Class。通常它把值的实际 Class 沿单继承链向上匹配，因此 `err is error`、`new Child is Base`、`'text' is string` 都成立；额外地，所有动态对象值都满足 `value is object`，无需显式继承内置 `object` Class。`null is string` 安全地返回 `false`。右操作数不是 Class 才会产生运行时错误；例如 `1 is 1` 非法。由于 `null_t` 不公开，通常不写 `null is null_t`，但 `null is type(null)` 仍为真。

每个通过运行时标准入口创建的 Class 都有静态函数字段 `inherits`，用 `Child.inherits(Base)` 判断 Child 是否等于或派生自 Base；它只检查 Class 继承关系，不检查普通值。该字段是捕获所属 Class 的普通 CFunction，不接收隐式 receiver，参数必须是一个 Class。脚本定义、内置注册和嵌入 API 创建 Class 时都统一使用 `VM::make_class`，从而保证该字段存在；底层原生扩展也应使用此入口，而不是直接 `allocate<ClassObject>`。

`src/alang/array.h` 提供内置原生 Class `array`，每个 VM 构造时自动注册。Array 保持普通 `ObjectInstance` 的值类型，元素由原生数组存储。数组由 `array.create(values...)` 创建，初始元素按实参顺序保存，零参数时仍创建空数组；`array.from(iterable)` 依照统一迭代器协议把每轮第一个返回值收集到新数组。实例提供 `push(value)`、`extend(iterable)`、`pop()`、`set(index, value)`、`get(index)`、`size()`、`find(value)`、`find_if(predicate)`、`insert(index, value)`、`remove_at(index)`、`remove_if(predicate)`、`resize(size)`、`clear()`、`to_string()`、`sort([less])` 和 `sort_by(key)`。`push`、`extend`、`insert` 原地修改且不返回值；`extend` 接受任意 iterable，自身扩展自身时复制调用开始时的元素；`pop` 删除并返回末尾元素，空数组上调用会报错；`remove_at(index)` 按下标删除并返回指定元素；`remove_if(predicate)` 删除所有谓词为真的元素并返回删除数量。`find(value)` 使用 `==` 查找，`find`、`find_if` 都返回首个匹配元素的 0 基下标，未找到返回 `null`；predicate 接收一个元素，其第一个返回值按普通布尔转换规则处理，零返回值等价于 `null`。`find_if` 和 `remove_if` 的 predicate 及 `find` 的相等比较元方法不得改变数组长度。`insert` 的合法下标范围是 `0..size`，其余基于元素的下标要求是范围内的非负 `Int`。`set` 只替换已有元素，追加使用 `push`。`resize` 缩小时释放被移除的值，扩大时用 `null` 填充新位置。`to_string()` 返回 `[value1, value2]` 形式的浅层字符串，各元素使用与 `print` 相同的表示；嵌套 Array 暂不递归展开，后续可改为统一的字符串转换元方法。`sort()` 使用语言的 `<` 比较规则原地升序排列，`sort(less)` 则调用 `less(left, right)` 判断前者是否应排在后者之前，因此可以定义降序或其他顺序；`sort_by(key)` 先按原顺序对每个元素恰好调用一次 `key(value)`，缓存其第一个返回值，再使用这些 key 的 `<` 做排序，适合计算成本较高的映射。三种形式底层都使用 `std::stable_sort`，在比较规则或 key 下等价的元素保持原有先后顺序；key 函数不得改变数组长度。Array 自身实现 `__eq` 和 `__cmp` 元方法：相等比较要求长度相同且元素逐项 `==`；顺序比较逐项取得三态顺序，首次不等时返回该顺序，等价前缀之后由长度决定。因此四种顺序运算符都具有字典序语义；与非 Array 比较是否相等为 `false`，顺序比较则报错。数组可保存任意 `Value`，变量复制数组时共享同一实例。Array 原生实现 `__iter`，所以可以直接写 `for (value in arrayValue) { ... }`；每次进入循环都会创建独立的 CFunction iterator closure，其 closed upvalue 保存目标 Array 和从 0 开始的当前下标，因此嵌套遍历互不干扰，数组中的真实 `null` 也会正常产出。`array.create` 与 `array.from` 是 Class 静态 CFunction 字段，不接收 receiver；其余操作是实例 method，VM 会把 Array Object 放入参数 0。原生实例沿用普通 Object 的成员分派，但由宿主派生的 `ArrayObject` 保存实际数据；`new array` 会在运行时报错，避免生成不带原生存储的普通 `ObjectInstance`。

`array.from` 还接受没有 `__iter`、`__call` 的 `PlainObject`：从 Int key `0` 开始逐项读取自身字段，遇到第一个不存在的 key 就停止。字段存在但值为 `null` 时会保留这个元素；更高下标即使有值，也不会跨过中间的缺口。读取自身字段不触发 `__get`。如果对象显式提供 `__iter` 或 `__call`，仍优先使用原有迭代器协议；非函数 `__iter` 仍报错。此回退仅用于 `array.from`，不改变 `for` 或 `array.extend` 的协议。

Array 的 `a[index]`/`a[index] = value` 通过原生 `__get/__set` 访问元素，编译器为数组字面量生成专用构造与追加指令；普通下标访问仍复用现有成员指令。Int key 必须在 `0..size-1`，负数和越界报错；写入不追加。非整数 key 保留普通动态字段语义（包括 Float key，`0.0` 不作为下标 0）。原始 fields/methods 仍优先：`object.set(a, 0, value)` 可以显式建立遮蔽元素的字段，删除后恢复元素访问；`object.has/keys/items` 只处理这些 fields，不枚举 Array 元素。冻结 Array 会拒绝下标赋值，现有 `push/set/resize` 等原生方法仍按原先规则操作内部存储，`freeze` 不表示深度冻结原生容器。C++ 可在 `alang/array.h` 使用 `make_array(vm)`、`as_array(value)`，Bytes 的同等入口是 `make_bytes(vm, size, byte_order)`、`as_bytes(value)`；返回 Value 在跨后续 GC 分配前需显式保活。

内置 Class `thread` 使用相同的原生 Object 扩展方式，但由 VM 自动注册。`thread.create(function)` 接收字节码 closure 或 CFunction，并返回持有该入口函数的 Thread Object；`thread.current()` 返回正在执行调用的 Thread Object，在顶层代码中是 main thread，在 worker 入口及其普通函数调用中是该 worker。对应的 C++ API 是 `VM::current_thread()`。`new thread` 不合法。Ready Thread 的第一次 `threadObject.run(arguments...)` 把所有显式实参转交入口函数；执行到 `yield` 时，本次 `run` 得到 yield 的零个、一个或多个值，Thread 保留完整调用栈并进入 `Suspended`。对 Suspended Thread 执行无参 `run()` 会继续运行，最终入口函数 `return` 的值由最后一次 `run` 得到，状态进入 `Dead`。嵌套 `run` 返回后，`thread.current()` 会重新指向调用方。Dead 或正在 Running 的 Thread 不能再次运行。

Thread 状态以 Class field `thread.ready`、`thread.running`、`thread.suspended`、`thread.dead` 暴露，对应整数 `0`、`1`、`2`、`3`。每个 Thread Object 的 `state` 字段保存当前值：创建后为 `thread.ready`，执行期间为 `thread.running`，每次 `yield` 后为 `thread.suspended`，返回或运行错误后为 `thread.dead`。运行时仍以内部 `ThreadState` 为可信状态并在状态切换时重写 Object field，因此脚本即使给 `threadObject.state` 赋值，也不能改变 thread 的真实执行状态。main thread 永远不能暂停；它执行 `yield` 会得到 `yield is not allowed on the main thread` 运行时错误。

`threadObject.error()` 不接收显式参数，返回该 Thread 保存的 Error Object，没有运行错误时返回 `null`。读取不会清除错误，返回的 Error 保留最初的消息和调用栈。worker 失败时 `run()` 仍返回零个值，错误不自动传播到调用方，因此需要显式检查 `error()`，不能仅靠 `state == thread.dead` 区分正常结束与失败：

```alang
var worker = thread.create(fun() { return 1 / 0 })
worker.run()
var failure = worker.error()
if (failure is error) {
    print(failure.trace())
}
```

每个 VM 默认注册字符串 global `__version__`，内容采用 `alang 0.1.0 (build date, build time) [compiler architecture] on platform` 格式；例如在 VS 2022 的 64 位 Windows 构建中，`print(__version__)` 会输出类似 `alang 0.1.0 (Dec  9 2026, 18:00:00) [MSC v.1944 64 bit (AMD64)] on win32`。完整启动展示文本可以称为 interpreter banner，这个可查询的值本身称为 version string。VM 还注册变参 `print` CFunction；零个参数只输出换行，多个参数按顺序输出并用制表符分隔。string 直接输出内容，其他 Value 输出其普通文本表示，例如 `null`、`true`、`42`、`1.5`、`function@12`、`cfunction@0x7ff...`、`class Counter`、`object of Counter` 或纯字段对象的 `object`，最后写入换行。`print(f())` 会输出 `f` 的全部返回值；`print((f()))` 只输出第一个。CFunction 后的十六进制数是实际宿主函数入口地址；`object of Counter` 明确表示该值是 `Counter` Class 的 Object 实例。`print` 返回零个值，因而在单值上下文中，`var result = print('text')` 由调用后的 `AdjustResults(1)` 补成 `null`。globals 可保存字符串、基本值、字节码 closure、CFunction、Class 或 Object，后续内置函数和加载入口沿用同一张表。

一次编译若失败，尚未发布的 `CompiledUnit` 会失去临时 GC 根，后续收集即可整体回收，因此同一个 Compiler 与 VM 可以继续编译下一段代码。不同 chunk 当前不直接共享词法变量或编译存储，只共享 VM globals；通过 `import` 加载的 chunk 另由 VM 的模块缓存保留其返回的 Object。模块名搜索、资源包来源与热重载仍未实现。

`if` 和 `elseif` 的条件由 `TestFalse` 按统一真值规则检查源 `Value`，不修改源寄存器；条件为假时执行紧随其后的长 `Jump`，为真时跳过该 `Jump`。某个分支执行完成后以无条件 `Jump` 跳到整个条件语句末尾。因此最多执行一个分支，未选中的分支不会求值。条件使用与逻辑运算相同的严格布尔转换规则。

`while` 在条件代码之前记录循环起点，条件由 `TestFalse` 和紧随其后的长 `Jump` 判断并跳到循环末尾。循环体正常执行完成或遇到 `continue` 时，以 `Jump` 回到条件起点；`break` 生成待回填的 `Jump`，循环体编译完成后统一回填到循环末尾。编译器使用循环上下文栈保存这些目标，因此嵌套循环中的 `break` 和 `continue` 只影响最内层循环。

`for` 先把 iterator 表达式编译到隐藏 local。`PrepareIterator` 若找到 `__iter`，会把原对象作为 receiver 同步调用 factory，并用其第一个返回值替换该 local；随后解析并把最终 callable 快照保存到另一个隐藏 local，因此 iterator 和 callable 都由普通 VM 栈及 GC 根自然保活。`CallIterator` 每轮直接调用缓存 callable：Function/CFunction 接收零个参数，Object 的 `__call` 接收 iterator 作为唯一 receiver 参数。返回后，专用的 `TestNoResults` 在任何补齐发生前通过调用结果区的实际长度判断是否为零返回值；零值执行紧随其后的长 `Jump` 并结束循环，非零值跳过它，再由现有 `AdjustResults` 按循环变量数量截断或补 `null`。普通函数调用及其返回值调整路径不经过这条判断，仍保持原有语义。结束、`break` 和 `continue` 都沿用词法 scope 的按需 `CloseUpvalues`。

函数表达式的函数体编译到独立的 `FunctionPrototype::code`，外层函数只生成 `MakeClosure`，不再需要用跳转越过内嵌函数体。所有 `Jump` 目标都是当前函数内的指令下标，不是整个 chunk 或 VM 的绝对地址；`Jump` 使用 25 位 `Ax`，条件分支统一展开为 `TestFalse`/`TestTrue` 加长 `Jump`。命名语法糖和显式匿名函数变量初始化共用这条编译路径。调用表达式先预留连续实参／结果区，再按源码顺序求值 callee 和实参；receiver 与普通实参尽量直接生成到保留区，各自额外产生的临时槽随后即可复用。若实参可能调用函数或进行成员访问，local callee 会在求值实参前快照；全部实参均无副作用时则直接读取原 local，省略该 `Move`。调用指令使用连续区创建新调用帧，实际参数成为新帧的命名 local 或栈内变参区；VM 根据 closure 的 `arity` 把缺少的命名参数槽显式填成 `null`，但不截断多余实参。

固定实参调用生成 `CallValue` 或 `CallMember`；展开 `...` 时使用 `CallValueVararg` 或 `CallMemberVararg`；末尾实参是未加括号的调用时，内层调用不执行结果调整，外层使用 `CallValueResults` 或 `CallMemberResults` 从当前栈顶算出实参数量。动态调用把 callee 或结果槽放在连续实参区之前，内层调用的返回值可直接成为外层实参，无须创建临时 `std::vector<Value>`；成员调用还保留 receiver 并使用预哈希的名字常量。被调用者始终把实际返回值数量保留在调用方的结果区；普通调用后紧跟的 `AdjustResults` 再按接收者数量截断或补 `null`。零个、一个和多个固定数量的返回都使用 `ReturnValue`；末尾直接调用则跳过 `AdjustResults`，由 `ReturnCall` 根据当前栈顶转发固定前缀和该调用的实际结果。`FrameInfo` 只保存恢复调用者所需的栈帧与执行上下文，不保存接收数量。迭代器的 `TestNoResults` 在 `AdjustResults` 之前检查实际结果数量，因此仍能区分零返回值和一个真实的 `null`。所有数量的结果都直接存在 Value 栈中，不创建临时 `std::vector<Value>`。

编译器在每次分配 local 或临时寄存器时记录该函数达到过的最大寄存器顶部，并把结果保存为 `FunctionPrototype::stack_size`。字节码函数进入时，VM 按这个值一次性预留完整寄存器窗口；动态展开的变参若超过静态上限，再由对应调用指令显式追加预留。预留只改变 capacity，不推进逻辑 `top`，也不把整帧初始化为 `null`。某条指令首次写到 `top` 之上且跨过尚未使用的槽时，只把这些空洞补成 `null`，保证 GC 扫描区间内始终都是有效 `Value`。

值栈与调用帧栈共用自管连续槽容器，分别保存逻辑 `top` 与已分配 capacity；`Value` 不再提供公开默认构造，`FrameInfo` 保持 trivially-copyable。函数返回、结果截断、frame 弹出和 Thread 清理通常只移动各自的 `top`，不调用槽元素构造／析构，也不释放容量，所以下次达到相近调用深度时可以直接复用历史高水位。两种栈都只扩容、不自动收缩；容量最终随 Thread 被 GC 回收或 VM 销毁而释放。这样会让一次极深调用留下容量，但避免深度稳定的程序在 GC 后反复缩容、再扩容和搬运。GC 只把 Value 栈 `[0, top)` 与 frame 栈 `[0, frame_top)` 中的引用作为根，被逻辑弹出的旧槽不会继续保活对象。VM 分派循环使用已预留的 `_local`、`_at`、`_set_local` 和 `_set_at` 内部接口；面向 CFunction 的普通 `local`/`at` 读取要求索引严格小于当前 `top`，不会隐式扩容。

`CallValue` 指令遇到 Object 时还会执行 `__call` 分派。找到元方法后，VM 在原实参区前插入 receiver，再复用普通 Closure/CFunction 调用路径；因此字节码不需要独立的元方法调用指令，返回后也统一由调用点后的 `AdjustResults` 处理接收数量。

变参值与普通实参统一保存在 Value 栈。进入变参字节码 closure 时，VM 把变参区放在当前 `fp` 之前，命名 local 从 `fp` 开始，因此写入 `local[0]` 不会覆盖第一个 `...`。Thread 只记录当前变参区的绝对 `vararg_base` 和 `vararg_count`，`FrameInfo` 只保存调用者的这两个整数；不再为每层调用维护 `std::vector<Value>`。`GetVararg` 按栈区间下标读取，越界得到 `null`；变参调用把该区间复制到新调用的连续实参区；`ReturnVararg` 在固定返回值之后重排栈内变参。嵌套普通调用、CFunction 调用或 method 调用返回后会恢复调用者的区间元数据。

`YieldValue` 与 `YieldVararg` 使用和返回指令相同的连续寄存器和栈内变参区，但不会调用返回帧处理。VM 只记录 yield 值在 worker 栈中的位置和数量，并在切回调用方时直接复制；不为任意数量的 yield 值创建临时 `std::vector<Value>`。暂停期间 worker 的值栈、调用帧、当前函数/IP、变参区元数据和 open upvalue 都保持不变，因此 yield 可以发生在任意深度的递归函数中。恢复时直接继续解释现有帧，不重新调用入口 closure。

多重赋值编译时先解析全部目标，再把每个保留的右值快照到连续临时 local，最后统一写入目标 local 或 upvalue。这保证 `a, b = b, a` 以及闭包变量之间的交换都不会受到写入顺序影响。右侧最后一次调用会按剩余目标数预留连续返回槽；非最后一次调用处于单值上下文，只保留第一个结果。多变量声明复用同一个多值求值过程：编译器先检查全部名字并为其分配已初始化为 `null` 的 local，再求值右侧并写回，因此不需要新增 VM 指令。二元运算的左值、调用目标、成员 receiver 和已经求值的实参也会在后续子表达式可能产生副作用前保留，避免后续调用改写同名 local 后改变先前已求出的值。

`ClassPrototype` 记录类名以及每个方法对应的函数原型；`MakeClass` 根据函数原型创建 `ClosureObject` 并存入 Class 自己的方法哈希表。存在 `extends` 时，编译器随后生成 `SetClassBase`，在运行时检查父值是 Class、拒绝继承环并连接单一 `base` 指针。Class method 与普通函数共用 `compile_function_prototype`，因此函数体的入口、arity、命名参数、变参标记、upvalue 和 GC 对象实现完全一致；method 编译入口只额外检查 receiver 参数并把函数原型登记到 Class。`NewObject` 检查操作数确实是 Class，并确认整条继承链都允许 `new`，再创建空字段哈希表并让 Object 引用最具体的 Class。静态成员读取使用融合的 `GetMemberConst`；动态名称读取、赋值和调用分别使用 `GetMember`、`SetMember` 和 `CallMember`，末尾 `...` 的成员调用使用 `CallMemberVararg`。

编译成员调用时会直接生成固定布局：调用基址 `base` 保存 receiver，并同时作为返回值槽；调用处写出的实参依次放在 `base+1` 开始的位置，成员名由 `LoadConst` 放入独立寄存器。`CallMember` 的 A、B、C 操作数依次保存 base、名字寄存器和本次调用的固定实参数量，因此同名成员使用不同参数个数调用时仍只共享一个字符串常量。命中 Object method 后，`CallMember` 直接以 `base` 建立 VM 帧，所以源码声明的第一个 receiver 形参对应 `local[0]`，其余命名形参对应 `local[1...]`。method 的 `arity` 就是源码命名形参数量，不再由编译器偷偷加一；实际调用参数数量仍是“receiver + 调用处实参数量”。宽松绑定规则与普通函数一致。变参 method 的 arity 为零时，receiver 和全部调用实参都进入 `...`；有固定形参时，先绑定包含 receiver 在内的固定部分，剩余部分进入 `...`。

如果同名 Object field 是 Function，VM 会先沿 Class 继承链查询是否存在同名 method。存在时字段闭包作为 method override 从调用基址建帧并接收 receiver；不存在时作为普通 callback 从 `base+1` 建帧，只接收源码中写出的显式参数。调用帧会单独记录返回槽，所以两者的返回值都写回调用基址，且都不需要搬移参数。两条路径都采用相同的宽松实参绑定规则。

`Function` 与 `CFunction` 是不同的 `ValueType`，但都是可调用值，payload 开头都保存 `ClosureObject*`。`ClosureObject` 使用 `Kind` 标记实现类型；字节码 closure 保存 `CompiledUnit*`、函数原型索引和函数内入口，CFunction 保存 `int (*)(VM&)` C/C++ 函数指针。命名形参数量 `arity`、变参标记、GC 追踪、upvalue 数组和可调用性检查由两类函数共享。普通 `make_c_function(function, arity)` 不捕获值；带 captures 的重载会把每个捕获值保存到 GC 管理的 closed `UpvalueObject`，CFunction 可通过当前 closure 的 upvalue 读写持久状态，Array iterator 使用的就是这条路径。函数复制和赋值共享同一个 closure，函数相等比较采用 closure 对象身份。需要同步执行脚本 closure 的 CFunction 可以使用 `VM::call_from_c_function`；VM 会运行到该嵌套调用返回，再由统一调用帧恢复原生调用上下文，避免递归嵌套的宿主回调继续误执行外层帧。普通 load API 不使用这条同步回调路径，只返回尚未执行的 closure。

CFunction 同步执行并遵守与字节码函数一致的帧布局：命名参数位于当前帧 `local[0..arity)`，缺少的槽为 `null`；`vm.current_thread()->argument_count()` 从当前调用帧读取本次调用的实际参数数量，多出的实参继续位于后续 local，因此原生扩展可以读取全部实参，包括由 `...` 展开的参数。宿主函数把结果写入 `local[0..result_count)`，其 C++ 返回值表示结果数量。VM 随后把全部实际结果写回调用基址，再由调用点后的 `AdjustResults` 按接收者数量调整。CFunction 因此可以返回零个、一个或多个值，且普通调用、成员字段 callback、method override 和 `VM::call` 都走同一套分派。CFunction method 的实参数量和 `arity` 都包含位于参数 0 的 receiver，静态字段函数则不包含。字节码函数与 CFunction 都建立统一调用帧，帧顶同时保存当前 closure 和实参数量。固定参数、变参、多返回值和 Class 注册的完整扩展示例见 [`cfunction-extension.md`](cfunction-extension.md)。

### 12.1 Lua 风格 open/closed upvalue

每个 `UpvalueObject` 使用 union 表示两个互斥状态：

- `open`：保存被捕获变量在值栈中的绝对下标；
- `closed`：保存从栈槽搬出的独立 `Value`。

这里保存栈下标而不是 `Value*`，所以值栈重新分配连续存储后不会留下悬空指针。同一个活动栈槽只会创建一个 open upvalue；在同一作用域中创建的多个闭包会复用它，因此能彼此观察到赋值。离开包含被捕获 local 的块时，编译器生成 `CloseUpvalues`，VM 将指定 local 槽及其后的 open upvalue 复制到 union 的 `closed` 成员；正常块尾、`break`、`continue`、循环的每次迭代结束和函数返回都遵循这条规则。编译器在整个函数编译完成后回填较早的 `return`，因此即使捕获关系在源码后部才被发现，该返回路径也会跳到 `CloseUpvalues` 与原返回指令组成的出口；完全没有被捕获 local 的函数不产生关闭指令。关闭完成后编译器恢复到进入 scope 时记录的 local 寄存器顶部，后续兄弟 scope 可以复用相同槽；若两个逃逸闭包先后捕获同一物理槽，前一个 upvalue 已经 closed，后一个会创建新的 open upvalue，二者不会串值。唯一例外是运行时错误展开：错误会绕过正常字节码控制流并直接丢弃调用帧，因此 VM 必须强制关闭该帧内仍然 open 的 upvalue。之后闭包仍访问同一个 upvalue 对象，只是访问目标从栈槽切换成了闭合值。

函数原型的每个捕获描述符具有两种来源：

- 捕获直接父函数的 local；
- 捕获直接父函数已有的 upvalue。

编译器解析祖先变量时会逐层给中间函数增加第二类描述符。因此即使中间函数没有直接读取该变量，也会把同一个 upvalue 传给更深的闭包，支持三级及更多层捕获。读写分别生成 `GetUpvalue` 和 `SetUpvalue`。

例如：

```alang
fun outer(start) {
    var value = start
    fun middle(step) {
        fun inner( ) {
            value = value + step
            return value
        }
        return inner
    }
    return middle
}
```

`inner` 对 `step` 是“捕获父 local”，对 `value` 是“捕获父 upvalue”；`middle` 则自动从 `outer` 捕获 `value`。`outer` 和 `middle` 返回后，两者都切换为 closed 状态，`inner` 仍可继续修改它们。

### 12.2 Value 与短字符串布局

`Value` 固定为 16 字节：前 15 字节是 `char payload[15]`，最后 1 字节是 `ValueType`。整数、浮点和对象指针通过固定大小的 `memcpy` 在 payload 开头读写，短字符串则直接使用整个 payload。这个布局只使用标准 C++，不依赖 `#pragma pack` 或显式对齐，也不会执行未对齐的整数、浮点和指针访问。编译器通常会把这些固定 8 字节的 `memcpy` 优化成适合目标平台的读写指令。

`ValueType` 的最高两位编码数字类别：`Int` 为 `01 << 6`，`Float` 为 `11 << 6`，其余类型的这两位均为 0。因此 `(left_type & right_type & VALUE_TYPE_NUMBER_BIT) != 0` 当且仅当两个值都是数字；数字掩码不能省略，因为非数字类型的其他位也可能相同。在已经确认两个值都是数字后，只有 `Int | Int` 不等于 `ValueType::Float` 的编码，可以直接进入 64 位整数运算；其余组合统一转换到浮点路径。

第 5 位（`VALUE_TYPE_GC_BIT = 1 << 5`）表示 payload 保存 GC 对象指针。`Function`、`CFunction`、堆 `String`、`Class`、`Object` 和 `PlainObject` 均带此标志，`is_gc_object()` 只需一次按位与判断；`Null`、Bool、Int、Float 和内联 ShortString 不带该标志。它与数字标志互不重叠，新增 GC 类型时也必须设置此位。`Null` 编码仍为 0，值栈的全零初始化保持有效，Value 的 16 字节布局不变。

不能在保持纯标准布局的同时直接使用 `union { char bytes[15]; uint64_t data; }`：union 必须满足 `uint64_t` 的对齐要求，其 15 字节大小会向上补齐为 16 字节，再加独立的类型字段后，整个 `Value` 通常会成为 24 字节。

`ShortString` 最多内联保存 14 字节，剩余 1 字节保存结尾 `\0`；15 字节以上的字符串使用 GC 管理的 `StringObject`。包含内嵌 `\0` 的字符串即使不超过 14 字节也使用 `StringObject`，从而保留完整长度。两种表示在语言层都属于 `string`，打印、布尔转换、比较和连接统一通过 `as_string_view()` 访问。短字符串不属于堆对象，因此不参与 GC。

### 12.3 内置成员协议

`arr.unpack()` 是 Array 实例方法，按顺序返回全部元素；空数组返回零个值，`null` 元素保留。末尾实参位置的调用会展开所有结果，例如 `f(arr.unpack())` 可把数组元素传给普通函数或变参函数；非末尾位置只取第一个结果。此操作不修改数组，动态展开的实参数量不受字节码固定实参字段的 255 限制。

成员名以普通字符串 `Value` 保存在当前函数的常量池中，并与同内容的字符串字面量或 global 名复用。静态字段访问生成融合的 `GetMemberConst`，避免额外的 `LoadConst`；通用 `GetMember` 从寄存器取得动态名字。成员调用的固定实参数量直接编码在 `CallMember`/`CallMemberVararg` 指令中，不再属于成员名称元数据。

每种运行时值都由 `VM::type_of` 对应到一个类型描述 Class。基础值仍保持紧凑表示，不会为了访问成员临时包装成 Object：Int 直接查 `int` Class，Bool 查 `bool` Class，短字符串和堆字符串共同查 `string` Class。ObjectInstance 返回自身持有的最具体 Class；纯字段对象返回 `object` 类型描述，但成员分派只访问自身 fields，不从该描述 Class 继承 method。原先按 `ValueType` 切换的独立成员描述表已删除，因此基础类型、原生 Object 和脚本 Class 实例共用 Class 的继承与查找逻辑。

Class 分开保存两类成员：`fields` 是从 Class 值本身访问的动态静态成员；`methods` 是自动接收实例值作为参数 0 的实例方法。methods 沿单继承链查找。运行时目前没有 property/getter 协议；需要计算结果的成员统一写成零参数 method，例如 `text.size()`。

用户定义 Object 的动态字段来自实例自己的 `ValueFields`（即以 `Value` 为键和值的开放寻址 `ValueMap`），methods 则保存在继承链中的各个 Class 上。基本类型键按“类型和值”区分，因此 `1`、`1.0` 和 `true` 是三个不同的键；短字符串与堆字符串统一按内容比较；Function、Class 和 Object 等堆对象按“运行时类型和对象指针”区分。字段哈希与相等判断不会调用脚本元方法。Class 实例读取顺序为“Object field → Class method”；只读取 method 会提示必须调用。`SetMember` 会覆盖已有 Object field，或者按名称动态创建一个新 field。基础值不能动态写 field，只能查找对应 Class 的 method。

`object.create()` 创建一个不属于任何脚本 Class 的纯字段对象。它没有 `class_value`、继承链或 methods 表，不能用于 `new`；成员读取和赋值只操作自身 fields。字段仍可保存任意 Value，包括 Function 和 CFunction；`value.callback(arguments)` 把函数字段当普通 callback 调用，不注入 `value`。纯字段对象可以在自身 fields 中定义 `__get`、`__set`、`__call`、`__iter` 及运算元方法，这些协议仍显式接收对象本身。`object` global 是不可 `new` 的内建类型描述及 `create` 静态函数的承载者，不参与所创建对象的成员分派。纯字段对象适合模块导出、配置、记录和临时命名空间。

`object` 同时提供对任意 FieldObject（Class、Class 实例、纯字段对象）的静态字段工具，避免与对象自身的同名字段冲突：

| 接口 | 语义 |
| --- | --- |
| `object.has(obj, key)` | 自身 fields 是否包含 key，值为 null 也返回 true |
| `object.get(obj, key)` | 直接读取自身字段，不触发 `__get`；不存在返回 null，用 has 区分缺失/null |
| `object.set(obj, key, value)` | 直接写入自身字段，不触发 `__set`；返回 obj，冻结时出错 |
| `object.erase(obj, key)` | 删除自身字段，返回是否删除；冻结时出错（包括不存在的 key） |
| `object.set_weak(obj, weak_keys, weak_values)` | 设置自身字段表的弱键/弱值模式并返回 obj；冻结时出错 |
| `object.weak_mode(obj)` | 返回两个 Bool：当前的 weak_keys、weak_values |
| `object.keys(obj)` | 返回每次产出一个 key 的迭代函数 |
| `object.items(obj)` | 返回每次产出 key、value 两个值的迭代函数 |

`keys/items` 不查继承链、不包含 methods，也不触发 `__get/__set`。删除元方法也更新缺失缓存；删除自身的覆盖字段后可重新看到继承的行为。字段名仍可为任意 Value，沿用字段哈希的类型/值规则，不调用脚本相等元方法。

`FieldObject` 与 `frozen` 并列保存 `weak_keys`、`weak_values`，默认均为 false。弱模式只作用于自身 fields，不影响 Class 的 methods、继承链或 Array 的元素。开启弱 key 后，每个 key 必须是对象实例（包括 PlainObject）；开启弱 value 后，每个 value 也必须是对象实例。字符串、数字、布尔值、null、函数和 Class 值均不符合弱侧的类型要求。开启或切换模式会先检查已有字段，若不符合要求则报错且原模式不变；之后新增或覆盖字段也会检查。仅弱 key 时，已从其他路径存活的 key 才会使对应 value 存活；value 反向引用 key 不会单独保活这条记录。仅弱 value 时 key 仍被字段表保活；两者都弱时，任一对象死亡都会删除整条记录。GC 在清扫前删除失效字段，因此读取或遍历不会遇到悬空引用。`object.keys/items` 创建的是强引用快照，持有迭代器期间会暂时保活其中的对象。冻结对象不能更改模式，但已有弱字段仍可能因 GC 消失，因此不应把冻结弱对象当作字段结构恒定的配置。GC 何时运行不确定，不应依赖弱字段删除来及时关闭文件等资源。

C++ 侧通过 `FieldObject::set_weak_mode` 修改弱模式，避免字段表的追踪模式失配。

Class 值当前自带 `inherits` 函数字段，因此直接将整个 Class 的字段表设为弱键或弱值会因已有字段不符合要求而失败；普通对象实例和 PlainObject 可以使用弱模式。

`keys/items` 取得的是创建时的浅快照，顺序未指定；循环内可以修改或删除原对象字段。快照保存的对象引用由 GC 追踪，修改引用对象内部仍会被看到。`keys` 仅保活 key，`items` 保活 key 和 value；快照直到迭代函数被回收才释放。`null` key/value 正常产出，返回零个值才表示结束；不依赖 Array 扩展：

```al
var record = {.name: 'alang', .optional: null}
for (key, value in object.items(record)) {
    print(key)
    object.erase(record, key)
}
```

`keys/items` 都是 `object` Class 的静态函数，不占用被遍历对象的 fields。

对象字面量直接创建纯字段对象，语法为 `{ ObjectFieldList? }`，字段之间用逗号分隔并允许末尾逗号：

```text
ObjectField     ::= '.' Id ':' Expr
                  | Expr ':' Expr
ObjectFieldList ::= ObjectField (',' ObjectField)* ','?
```

`.name: value` 把 `name` 直接作为 String key；`'name': value` 中字符串字面量自然也产生 String key。没有点号或引号时，冒号左侧是普通表达式并在运行时求值，所以 `{key: value}` 使用变量 `key` 的当前值，而不是字符串 `'key'`。冒号表示 key/value 对应关系，与对象创建后的赋值 `object.name = value` 明确区分。key 与 value 都严格从左到右求值；重复 key 由后面的项覆盖。初始化使用内部的直接字段写入，不触发新对象中先前字段定义的 `__set`。

方括号字面量 `[first, second, ...]` 直接创建内置 `array` 实例，元素按从 0 开始的顺序追加。允许空字面量 `[]`、换行和末尾逗号；元素表达式从左到右各求值一次，作为单值存入。它与后缀下标访问可以组合，例如 `[10, 20][1]`，也直接支持 `push`、`size` 和 `for` 迭代。花括号 `{0: 10, 1: 20}` 仍创建 `PlainObject`，两者不再等价。

动态下标使用 `object[key]` 读取、`object[key] = value` 写入，key 是任意可求值为 `Value` 的表达式。字符串 key 与点号成员共享同一个字段，例如 `object['name']` 与 `object.name` 互通；非字符串 key 只参与 fields 查找，不参与 Class method 名称查找。缺失字段仍按现有规则调用 `__get(self, key)` 或 `__set(self, key, value)`，传入的是未经转换的原始 key；没有 getter 且对象未冻结时，读取缺失字段返回 `null`。冻结检查同样适用于下标赋值。Class 的非字符串静态字段沿单继承链读取，写入当前 Class 自身。`object[key]()` 先按普通下标取得值，再作为普通 callable 调用，不自动注入 receiver。编译器直接复用 `GetMember` 和 `SetMember`，点号访问继续使用字符串常量版本 `GetMemberConst`，没有增加方括号专用字节码。

每个 `FieldObject` 都有内部 `frozen` 状态。global `freeze(object)` 将 Class、Class 实例或纯字段对象冻结，`unfreeze(object)` 将其解冻；两者都返回传入的同一个 Value，因此可以直接写 `var config = freeze({...})`。冻结是浅层的：它禁止新增、覆盖和删除字段，并且在 `__set` 分派之前拒绝赋值，但不会递归冻结字段中引用的其他对象。未冻结对象读取缺失字段返回 `null`；冻结对象读取缺失字段则报错，因此冻结也表示字段结构已确定。解冻后恢复普通缺失字段读取和写入。传入基础值或其他不含 fields 的值会产生运行时错误。原生对象由 VM 自己维护的内部状态不属于动态 fields，必要时可通过内部 unchecked 写入口更新。

VM 注册完成后会默认冻结所有内建 Class，包括基本类型、`object`、`string`、`thread`、`error` 和内置的 `array`，避免脚本意外覆盖内建静态字段；显式调用 `unfreeze` 仍可重新开放。运行错误产生的 Error Object 也是冻结的错误快照。用户定义的 Class、普通 Object、Array 实例和 Thread 实例不默认冻结：它们仍可承载脚本自己的动态字段，Array 与 Thread 的原生状态也继续由各自接口维护。

Object 成员缺失时支持 `__get(self, name)` 和 `__set(self, name, value)` 元方法，两者必须是 Function 或 CFunction。读取严格按“Object field → Class method → Object `__get` field → Class 继承链中的 `__get` field”处理；字段即使显式保存 `null` 也算命中，不会调用 `__get`。以上全部未命中时，未冻结的 Object 或 Class 返回 `null`，冻结的 Object 或 Class 报缺失成员错误；读取已声明 method 而不调用仍报错。调用缺失成员时先用相同规则取得值，再把它当普通 callback 调用，不额外注入 receiver，因此未冻结对象的缺失成员调用会报告该成员不可调用。赋值会先直接覆盖已有 Object field；与 Class method 同名时仍直接创建 Object field 以遮蔽 method；只有全新名称才按“Object `__set` field → Class 继承链中的 `__set` field”调用 setter，没有 setter 时创建普通 Object field。Class 自身的静态成员读写不触发这两个实例元方法。

所有元方法统一使用 `MetaMethod` 枚举，并在每个拥有 fields 的 Object 和 Class 上用一个 32 位位图缓存“该对象自己的 fields 中不存在某元方法”。查找 Class 元方法时逐层检查每个 Class 自己的缓存，因此运行时向任意基类加入元方法只需使该 Class 对应 bit 失效，不需要维护派生类反向列表。通过 `set_field` 写入或 `erase_field` 删除元方法会自动清除相应的缺失 bit；缓存只记录不存在，不缓存函数地址。

当前使用 STL 哈希表只是实现阶段的过渡方案。空表在 MSVC 下仍有显著的对象大小和默认构造分配成本；实测数据、自有开放寻址 hash map 的目标以及迁移约束记录在[实现路线图](roadmap.md#stl-空容器成本与自有-hash-map)中。

Class 值也拥有一份独立的 `ValueFields`，所以类定义完成后可以用普通成员赋值动态添加静态成员，不增加专门语法：

```alang
class Counter {}
Counter.kind = 'counter'
Counter.combine = fun(left, right) { return left + right }
print(Counter.kind)
print(Counter.combine(20, 22))
```

静态成员可以保存任意 Value，包括函数。Class 函数字段按普通函数调用，不自动传入 Class；Class method 也可以从 Class 值上读取为普通 Function，由调用者显式传入 receiver。读取 Class 成员时沿“当前 Class → base 链”逐级查找，每一级先查静态 field、再查 method，因此当前层成员遮蔽祖先成员、同层 field 遮蔽 method。给子类成员赋值总是写入子类自己的静态字段表并遮蔽读取结果，不修改父类 field 或 method。Object 实例字段仍与 Class 静态字段隔离，实例读取不会自动回退到 Class 静态成员。

`ClassObject`、`ObjectInstance` 和 `PlainObject` 在 C++ 中共同派生自 `FieldObject`；该中间层只统一 `ValueFields`、自身字段读写、自身元方法缺失缓存和 GC 标记，不包含 Class method 或继承查找。`ClassObject` 没有标记为 `final`，为后续原生 Class 特化保留派生能力。语言层继承仍只由 `ClassObject::base` 表示；`ObjectInstance` 引用其最具体的 `class_value`，`PlainObject` 则没有 Class 指针。Class 静态字段、Class 实例字段和纯对象字段始终是相互独立的空间，它们之间的引用由追踪式 GC 扫描。

Object field 可以保存任意 Value。字段与方法同名时字段优先；若这个字段可调用，它会作为 method override 调用并把 `obj` 作为第一个调用参数。不与 method 同名的可调用字段是普通 callback，只接收调用处写出的参数；若字段值本身是带 `__call` 的对象，普通调用协议还会在最前面插入该 callable 对象自身。各路径都按最终参数布局宽松绑定参数。

每个 VM 默认注册一个不可 `new` 的 global Class `string`，提供以下静态函数：

- `string.concat(values...)`：连接零个或多个 String，零参数返回空字符串；任何非 String 实参都会报错。语言不再提供 `..` 连接运算符，也不生成专用连接字节码；
- `string.join(separator, values)`：使用 String `separator` 连接 iterable 依次产出的 String。它复用 `for (... in ...)` 的 Function、`__iter` 和 `__call` 协议；一次迭代返回多个值时只使用第一个，零返回值结束，空 iterable 返回空字符串；
- `string.format(format, values...)`：使用 `{0}`、`{1}` 等数字索引插入 Value 的普通文本表示；`{{` 和 `}}` 分别产生字面量花括号。非法占位符或参数不足时填入 `null`；未配对的花括号按字面量保留；
- `string.from(value)`：使用与 `print` 相同的普通文本表示显式转换任意 Value；传入 String 时直接返回原值。

String 值提供 `size()` method，返回字节长度的 `Int`，以及以下成员方法：

- `sub(start[, end])`：从 `start` 截取到包含端点 `end`；省略 `end` 时截取到末尾；
- `find(needle[, start])`：从 `start` 向后查找，默认从 `0` 开始；
- `rfind(needle[, start])`：从 `start` 向前查找，默认从末尾开始；
- `replace(old, replacement[, count])`：替换全部或最多 `count` 个不重叠匹配并返回新 String；`count` 必须是非负 Int；
- `split([separator])`：返回单次遍历的惰性 Function 迭代器，不依赖 Array 扩展，可直接用于 `for` 或传给接受 iterable 的函数。需要 Array 时，调用方可遍历结果并自行 `push` 到 `array.create()` 创建的数组中。显式分隔符不能为空，并依次产生开头、结尾和相邻分隔符形成的空字段；省略参数时按任意 ASCII 空白序列分隔，并忽略首尾空白和空字段；
- `starts_with(prefix)`、`ends_with(suffix)`：判断前缀或后缀；
- `lower()`、`upper()`：只转换 ASCII 字母，非 ASCII 字节保持不变；
- `trim()`：移除首尾 ASCII 空白；
- `to_number()`：按语言的十进制数字规则解析 String，允许符号、数字间下划线和至多一个小数点；首尾 ASCII 空白被忽略。成功返回 Int 或 Float，格式错误、整数溢出及非有限浮点结果返回 `null`。

`find` 和 `rfind` 成功时返回从 `0` 开始的字节位置，未找到时返回 `null`；显式负 `start` 从字符串末尾反向计算。所有静态函数和成员方法都保留内嵌 `\0`，文本分类及大小写转换暂时明确采用 ASCII 规则。

字符串下标从 `0` 开始；负下标从末尾反向计算，`-1` 表示最后一个字节。省略 `end` 表示截取到末尾，越界下标会向有效范围裁剪，反向区间或与字符串没有交集的区间返回空字符串。例如，`'hello'.sub(1, 3)` 返回 `'ell'`，`'hello'.sub(-2)` 返回 `'lo'`，`'hello'.sub(3, 1)` 返回 `''`。索引按字节计算，当前还不做 Unicode 码点拆分。

`ShortString` 和堆 `String` 共用同一成员表。字符串是不可变值，所有变换方法只读接收者并返回新 String，不提供 `clear`、原地替换等操作。String 实现不依赖可选的 Array 扩展；`join` 只使用统一 iterable 协议，`split` 返回的迭代器也不创建中间 Array。对 String 等基础值，读取不存在的成员、读取方法而不调用、把字段当方法调用，以及传入错误参数数量或类型都会产生运行时错误。

语言中的序列索引统一采用 `0` 基约定；后续数组和其他可下标类型也使用从 `0` 开始的下标。

算术、整除/取模、位运算、移位、一元运算和比较都有对应 VM 指令。字符串连接通过普通的 `string.concat(...)` CFunction 调用完成。`TestFalse` / `TestTrue` 按统一真值规则判断任意 `Value`，并通过执行或跳过下一条 `Jump` 完成长条件跳转；VM 不再提供单独的 `ToBool` 指令。`and` 与 `or` 使用条件跳转实现短路，并在目标寄存器写入共享的布尔常量；它们不采用 Lua 返回操作数的语义，结果始终为 `Bool`。`??` 仅当左值为 `null` 时才求值并返回右侧，否则直接返回左值；不会进行布尔转换，也不会调用相等元方法。它低于 `or`、高于三目表达式，按右结合解析。

布尔转换用于 `!`、`and`、`or`、三目表达式、`if` / `elseif`、`while` 条件和原生库谓词：

- `Bool` 保持原值；
- `Null` 转换为 `false`；
- `String` 中空字符串为 `false`，非空字符串为 `true`；
- `Class`、Class 实例和纯字段对象默认是 `true`；若自身定义 `__bool`，则调用它，Class 实例还会沿基类链查找；
- `Function` 恒为 `true`；
- `Int` 和 `Float` 禁止转换为布尔值，进入布尔上下文会产生运行时错误。

逻辑非 `!` 以及短路逻辑 `and`、`or` 的结果都严格为 `Bool`。例如 `'' and (1 / 0)` 得到 `false` 且不会计算右侧，`'text' or (1 / 0)` 得到 `true` 且不会计算右侧。

`__bool(self)` 必须是 Function/CFunction，且第一个返回值必须是 Bool；返回零个值或其他类型都报错，不再对其结果递归做真值转换。对象自己的 `__bool` 优先于所属 Class 及基类的同名字段；Class Value 也可通过自身或基类字段提供 `__bool`。缺失元方法时仍按默认规则判断，新增、覆盖或删除字段会更新元方法缺失缓存。显式 `!object` 优先使用已有的 `__not`；若缺失，才对 `object` 执行 `__bool` 并取反。条件中的 `!object` 同样遵守这一优先级。

当前运行时规则：

- 数值算术接受 `Int` 和 `Float`，混合计算提升为 `Float`；
- `//` 使用向负无穷取整，`%` 与其保持一致；
- 位运算和移位只接受 `Int`；
- 顺序比较接受两个数值或两个字符串；
- `==` 和 `!=` 支持全部当前 Value 类型；
- 函数、Class 和 Object 相等比较使用各自的堆对象身份；调用非函数值会产生运行时错误；ClosureObject 调用不因实参与形参数量不同而报错，具体内置成员仍可自行检查参数数量和类型；
- 编译器报告变量重复声明和未声明变量；
- VM 运行错误通过 `vm.current_thread()->set_error(...)` 创建当前 thread 持有的 GC `ErrorObject`；内置 `print` 通过标准 C `fwrite`／`fputc` 将值的普通文本写入 VM 当前 output，不附加类型前缀。VM 默认使用 `stdin/stdout/stderr`，但只借用而不拥有这些 `FILE*`；宿主可以注入其他标准 C 流。测试用 `tmpfile()` 创建临时流并通过 `VM::set_output` 注入，直接检查 `print` 与 `io.stdout` 实际产生的输出，不依赖 C++ iostream 或平台文件描述符。

### Thread 执行状态

`VM` 保存共享的 GC、globals、成员定义和宿主字节码单元，同时持有 `main_thread` 与 `current_thread()`。值栈、调用帧栈、`ip`、当前 closure/compiled unit/function、实际参数数量、变参数组、open upvalue 表和运行错误都属于 `Thread`，不同 thread 之间不共享这些可变执行状态。main thread 在 VM 创建时进入 `Running` 状态；宿主原有的编译与 `VM::call` 默认都在 main thread 上工作。

`VM::create_thread(closure)` 通过 GC 创建一个 `Ready` Thread Object，并由该对象持有入口 closure。底层首次调用 `VM::run(thread, result_count)` 前可以把入口实参依次压入目标 thread 的栈；之后只能无参恢复 Suspended Thread。`run` 临时把目标设为 `current_thread()`，同步执行到下一次 yield、入口返回或运行错误。yield 和正常 return 都把本次结果按顺序追加到调用 thread 的栈，`result_count` 给出数量；yield 保留 worker 的栈与入口 closure，正常返回和错误则进入 `Dead` 并清理执行栈。失败时不向调用者栈写入结果，错误只保存在被运行 thread 的 `error` 中。所有路径都会恢复原来的 `current_thread()`。

open upvalue 除栈绝对下标外还保存所属 thread。这样一个 closure 即使交给另一个 thread 执行，也仍然读写捕获它的原 thread 栈；open upvalue 的 GC 追踪也会保活该 thread。VM 不保存所有创建过的 thread：脚本变量、对象字段、数组元素、closure/upvalue 等普通 Value 引用决定 Thread Object 的可达性。运行期间 `current_thread()` 和暂时离开 `current_thread()` 位置的调用 thread 会作为临时根保活。宿主若要让 `create_thread` 返回的裸指针跨越可能触发 GC 的分配，必须像其他裸 Object 指针一样使用 `RootGuard`。

### 追踪式 GC

每个 `VM` 拥有一个独立的 `GarbageCollector`。所有 `Object` 及其派生类必须通过 `vm.allocate<T>(...)` 创建；模板在 C++17 中用 `std::enable_if<std::is_base_of<Object, T>::value>` 限制 `T`，不允许普通 C++ 类型进入 GC 对象表。若以后启用 C++20，同一约束可以写成 `template<std::derived_from<Object> T>`。

`allocate<T>` 在申请对象内存之前检查阈值并按需执行 mark-sweep，然后构造对象并将完整对象指针加入 GC 的 `vector`。对象地址不随 `vector` 扩容而改变；若登记指针时分配失败，刚构造的对象会立即释放。GC 对象的构造函数不得再分配其他 GC 对象，从而避免扫描半构造对象。`from_instance`、`from_class`、`from_function` 等函数只把已经分配完成的指针包装成 `Value`，不会分配或触发 GC。sweep 使用 `remove_if` 删除未标记对象并压紧指针表，存活对象的标记同时清零以供下一轮收集。

自动收集的初始阈值为 1 MiB，只统计 GC Object 的分配大小。每次收集后若存活字节的两倍达到当前阈值，阈值最多倍增一次；若存活字节的两倍低于当前阈值的一半，阈值最多减半一次，且不低于 1 MiB；中间区间保持不变，避免一次回落过多造成抖动。脚本可以调用全局 `gc()` 立即执行一次完整收集，不返回值；C++ 侧仍可使用 `vm.gc.collect()`。

GC 根包括 VM 的 main/current thread、内置 thread Class、宿主 compiled unit、全局表以及显式 `RootGuard`。每个 Thread 既按普通 Object 追踪 Class 与动态字段，也追踪入口 closure、值栈 `[0, top)`、当前 closure/compiled unit、当前变参数组、调用帧保存的 closure/compiled unit/外层变参数组和 open upvalue；open upvalue 追踪其所属 thread，closed upvalue 追踪保存的值。Class 追踪其 base、静态字段和方法 closure，普通 Object 追踪最具体的 Class 与实例字段，closure 追踪 upvalue，原生 Array 还追踪全部元素。因此继承链、Class/Object、对象字段、数组、closure 和 thread 形成的引用都能正确追踪，变参中暂存的对象也不会被提前回收。

Ready/Suspended Thread 不需要显式关闭：没有外部引用时由 GC 回收。若外部 closure 仍引用其 open upvalue，所属 Thread 会继续存活；若 Thread 与 closure/upvalue 只构成不可达的环，则一并回收。VM 不提供指令预算或跨线程停止，不能从另一个 OS 线程并发修改 VM。

单对象分配返回后若立即写入栈或全局表，不需要临时根。一个尚未进入 VM 根的对象创建完成后，如果还要继续分配其他 GC 对象，则必须在整个构建事务中使用 `auto root = vm.gc.root(object)`。closure 捕获多个 upvalue、Class 创建多个 method closure，以及原生 Class 注册都遵循这个规则。宿主持有跨分配存活的裸 `Object*` 或 `Value` 时也应使用同一 guard。

## 13. 后续实现路线

后续功能、工程改进和优化工作的优先级单独维护在[实现路线图](roadmap.md)中。

## 14. 源码组织与构建

项目按接口和实现分离：头文件保存公开类型、函数声明、模板，以及足够短小的内联函数；状态机、语法分析、编译和 VM 执行循环等复杂实现放在对应的 `.cpp` 文件中。目录职责如下：

- `src/alang/`：alang 库的头文件与实现；
- `src/al/`：`alang` 命令行程序；
- `src/stdlib/`：可选标准库扩展及其统一加载入口；
- `tests/`：C++ 正确性和回归测试；
- `tests/scripts/`：由集成测试执行的 alang 源码，统一使用 `.al` 扩展名；
- `benchmarks/`：性能测试；
- `docs/`：语法和宿主扩展文档；
- `editors/vscode/`：`.al` 文件的声明式 VS Code 语法高亮扩展；
- `.vscode/`：MSVC 2022 的构建、调试和 IntelliSense 配置；
- `build/`：本地构建产物，不提交到 Git。

库内部及宿主代码以 `src` 作为 include 根目录；核心使用 `#include "alang/name.h"`，标准库使用 `#include "stdlib/name.h"`。`src/alang/` 内的主要文件职责如下：

- `token.h/.cpp`：Token 定义与词法状态机；
- `parser.h/.cpp`：AST 定义与语法分析；
- `compiler.h/.cpp`：AST 到 VM 字节码的编译；
- `bytecode.h/.cpp`：指令编码/解码、Op 和可读字节码输出；
- `compiled_unit.h/.cpp`：函数/Class 原型、源码调试元数据、GC 编译单元；
- `value.h/.cpp`：Value、闭包、对象和成员协议；
- `object.h/.cpp`：自身字段操作与 GC 管理的快照迭代器；
- `native.h/.cpp`：CFunction 参数/结果辅助和原生函数、方法注册；
- `embed.h/.cpp`：借用宿主 VM 的高层 C++ Runtime；
- `gc.h/.cpp`：对象分配、临时根与 mark-sweep；
- `thread.h/.cpp`：独立的值栈、调用帧、open upvalue、错误与 Thread 生命周期；
- `vm.h/.cpp`：运行时接口和 VM 执行；
- `stack.h/.cpp`：自管连续内存的运行时值栈、逻辑 top、容量预留与 GC 后按需收缩。

`src/stdlib/` 当前包含 `bytes.h/.cpp` 可变二进制缓冲区、`io.h/.cpp` 标准 C 文件接口、`math.h/.cpp` 数学与随机数接口、`os.h/.cpp` 进程与文件系统接口、`range.h/.cpp` 惰性整数迭代器、`time.h/.cpp` 时间接口，以及 `stdlib.h/.cpp` 的 `register_standard_library(VM&)` 全量注册入口。未来标准库继续沿用独立 `register_xxx(VM&)` 和统一注册入口；Array 已移至 `src/alang/array.h/.cpp`，由核心 VM 自动注册。

VS Code 的 `C/C++: 构建 alang 库` 任务会先把核心 `.cpp`（包括 `gc.cpp`）编译成 `build/alang.lib`；各测试编译自身及必要的测试辅助源文件，再链接该库。`C/C++: 构建 benchmark_fibonacci` 使用单独的优化版 `build/alang_release.lib`。手工构建其他宿主程序时也需要链接全部核心 `.cpp`，或链接由它们生成的静态库。

`C/C++: 构建 alang` 生成 `build/alang.exe`。命令行入口支持 REPL、文件和命令行源码三种形式：

```text
alang
alang [--max-call-depth N]
alang [--max-call-depth N] [--no-debug-info] [-d | -s] <file> [arguments...]
alang [--max-call-depth N] [--no-debug-info] [-d | -s] -c <code> [arguments...]
alang [--max-call-depth N] [--no-debug-info] -o <output.alc> <source.al>
alang [--max-call-depth N] [--no-debug-info] -o <output.alc> -c <code>
```

不带参数或只带 `--max-call-depth N` 时进入 REPL；该选项也适用于文件和 `-c` 模式。每次完成的输入仍编译成独立 chunk 和 `CompiledUnit`，source name 依次为 `<repl:1>`、`<repl:2>` 等。直接位于输入最外层的 `var`、命名函数和 Class 声明不使用短命的 chunk local，而是写入该 REPL 独有的普通字段环境对象；后续输入按“local → upvalue → REPL 环境 → VM global”解析名称，赋值也可更新 REPL 变量。块内声明和函数 local 仍遵循普通词法作用域。嵌套函数通过闭包捕获环境对象，因此跨输入定义的递归函数、Class method 和闭包都能读取并更新持久变量。环境不是 VM global，不会覆盖或修改嵌入宿主注册的 global；用 `var print = ...` 声明的 REPL 变量只在该 REPL 内遮蔽 `print`。

一段输入若能作为完整表达式解析，就执行并输出其单值结果；调用表达式产生零个返回值时不回显，产生多个返回值时只回显第一个，字面 `null` 仍会正常显示。其他输入按普通语句列表解析和执行，不自动输出。未闭合的括号、函数体或代码块通过 `ParseError::incomplete()` 进入续行输入，不依赖诊断字符串匹配。解析、编译或运行错误会输出诊断并清理本次 chunk 的临时栈状态，后续输入仍可继续；成功编译的新持久名称会先初始化为 `null`，所以即使本次执行在到达声明前失败，后续也不会读取不存在的环境字段。REPL 的环境作为隐藏固定参数传入 chunk，不会出现在顶层 `...` 中。连接终端时显示版本 banner、`>>>` 主提示符和 `...` 续行提示符；stdin/stdout 不是终端时省略这些交互文本，便于管道测试和脚本化调用。当前只使用标准 C 输入输出，不提供行编辑、历史记录或补全。

文件或 `-c` 代码正常执行时返回 `0`；用法错误、文件读取失败、语法错误、编译错误和运行时错误均返回非零值，诊断写到标准错误。`-s` 会输出统一常量池、函数/Class 原型和带参数的可读字节码，随后直接返回，不执行 chunk。`-d` 启动上述交互式源码断点调试器；`-d` 与不执行代码的 `-s` 互斥。CLI 使用 VM 自动注册的内置 `array`，因此三种执行方式拥有相同的内置环境。普通文件与 `-c` 执行时，CLI 把未经裁剪的 `argv[0..argc)` 依次转换为 string 并作为 chunk 实参，其中第一个值是 `alang` 可执行文件自身；文件模式的第二个值是源码文件名，`-c` 模式的第二、第三个值分别是 `-c` 和源码字符串。脚本可用 `var executable, source = ...` 等多变量声明按顺序提取，也可以把 `...` 继续转发给其他函数。

编译器集成测试不在 C++ 文件中内嵌完整脚本。`tests/test_aux.h/.cpp` 提供测试脚本路径解析：测试专用 `loadfile` 保留接收指定 Compiler 的入口，便于检查编译结果；测试 `dofile` 则把完整路径交给生产代码的 `alang::aux::dofile`。只关心执行结果时使用 `dofile`。生产 AUX 同时提供 `alang::aux::dostring`。词法器和 Parser 的单 token、单表达式等细粒度输入仍直接写在对应单元测试中，以保持断言和输入相邻。

`test_cli` 是命令行端到端测试。它通过 `_popen`（Windows）或 `popen`（POSIX）创建 `alang` 子进程，从管道读取真实标准输出，并检查进程退出码；错误用例把标准错误合并进同一管道后检查诊断。C++17 和标准 C 都没有跨平台的子进程 API，因此这里只把少量平台差异封装在 `tests/subprocess.cpp`。需要检查 VM 栈、对象、字节码或注入测试专用 CFunction 的用例仍保留进程内测试。

`editors/vscode/` 是不包含可执行代码的本地扩展，通过 TextMate grammar 为 `.al` 文件提供注释、字符串、数字、声明、关键字、运算符和成员访问高亮，并配置括号、单引号和缩进。开发时把该目录 junction 到 `%USERPROFILE%\.vscode\extensions\alang-language-support-0.1.0`，再执行 `Developer: Reload Window` 即可加载，不需要先生成 VSIX。高亮规则中的关键字和运算符应与 `src/alang/token.h` 文件顶部的表同步。

