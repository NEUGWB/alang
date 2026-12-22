# 用 CFunction 扩展脚本

本文说明如何用 C++ 函数向 alang 脚本提供原生能力，覆盖固定参数、变参、多返回值，以及 global、Class 静态字段和实例 method 的注册方式。完整的原生类型示例可参考 [`array.h`](../src/stdlib/array.h) 和 [`array.cpp`](../src/stdlib/array.cpp)。

## 推荐入口：`alang/native.h`

新的扩展可以用 `NativeCall` 简化参数检查与结果写回，不需要改变下面介绍的 CFunction ABI。它只借用当前调用，不拥有 VM，也不额外创建 GC 根；`name` 是借用的诊断名，需在本次函数调用期间有效，通常传字符串字面量。

```cpp
#include "alang/native.h"
#include "alang/vm.h"

int native_add(alang::VM& vm) {
    alang::NativeCall call(vm, "native_add");
    if (!call.expect_arguments(2) || !call.expect_type(0, alang::ValueType::Int) ||
        !call.expect_type(1, alang::ValueType::Int)) {
        return 0;
    }
    return call.return_value(alang::Value(call.argument(0).as_int() + call.argument(1).as_int()));
}

int native_swap(alang::VM& vm) {
    alang::NativeCall call(vm, "native_swap");
    if (!call.expect_arguments(2)) { return 0; }
    return call.return_values({call.argument(1), call.argument(0)});
}
```

- `argument_count()` 是实际实参数量，包括 method receiver。`argument(i)` 按值复制，缺少的参数返回 null；它不保存参数快照，写结果前仍应读完所需输入。
- `expect_arguments(count)` 或 `expect_arguments(min, max)` 检查数量；失败设置脚本 Error 并返回 false。
- `expect_type(i, type)` 检查 ValueType；String 同时接受短/长字符串，Function 同时接受脚本函数和 CFunction。
- `instance<T>(i = 0)` 用 `dynamic_cast` 检查原生 `ObjectInstance` 派生类型；`field_object(i = 0)` 接受 Class、Class 实例和纯字段对象。不匹配时设置脚本 Error 并返回 nullptr。
- `capture(i)`、`set_capture(i, value)` 读写当前 CFunction 的闭包捕获；越界属于扩展代码错误，抛出 `std::out_of_range`。
- `return_value(v)` 返回一个值；`return_values({a, b})` 返回多个值；动态数量可用 `set_result(i, value)` 后返回数量；零返回值直接 `return 0`。
- `return call.error(message)` 设置带函数名的脚本错误；不创建 NativeCall 时也可 `return native_error(vm, message)`。

原生注册分为两个明确入口，不再用 bool 区分 field/method：

```cpp
// owner 可以是 Class 或任意 FieldObject；普通函数字段不自动注入 receiver。
alang::set_native_function(vm, owner, "add", native_add, 2);
// class_value 是 ClassObject；arity 包含自动注入的 receiver。
alang::set_native_method(vm, class_value, "push", native_push, 2);
// 最后两个参数可提供捕获数组，保存为 closed upvalue。
alang::set_native_function(vm, owner, "next", native_next, 0, captures, capture_count);
```

两个入口都会覆盖同名成员，目标冻结时返回 false 且不修改；注册期间临时保活 owner、callable 和捕获值。注册结束后 owner 仍需由 global、VM 栈、其他可达对象或宿主 GC 根持有。所有 Value/Object 必须属于同一个 VM。`arity` 仍仅控制补 null 的参数槽，不代替数量检查。Array、Bytes、IO、Thread、String、Error、Math、OS 和 Time 已复用这些入口。

`native.h` 只依赖 Value，不要求包含整个 VM。要创建 VM、分配对象或操作 GC 时显式包含 `alang/vm.h`；要写自定义 native 类型，继承 `ObjectInstance` 并在 `trace` 中标记额外保存的 Value。完整例子及手工 ABI 如下。

## 1. CFunction ABI

CFunction 的类型定义在 `src/alang/value.h` 中：

```cpp
using CFunction = int (*)(VM& vm);
```

每个原生函数都遵守同一个调用约定：

```cpp
int native_function(alang::VM& vm);
```

- 实参位于当前 VM 帧的 `vm.current_thread()->stack.local(0)`、`local(1)`……中。
- `vm.current_thread()->argument_count()` 是本次调用真正传入的实参数量，也包括脚本通过 `...` 展开的参数。
- 函数将返回值依次写入 `local(0)`、`local(1)`……。
- C++ 函数的 `int` 返回值表示结果数量；返回 `0` 表示脚本函数没有返回值。
- 发生运行错误时调用 `vm.current_thread()->set_error(...)` 并返回 `0`。VM 看到非空错误后会终止当前执行，不会把这个 `0` 当作一次成功的空返回。

C++ 异常与脚本 Error 分开处理：CFunction 抛出的异常会在展开相关调用帧、关闭 open upvalue 和恢复执行状态后原样传播给宿主，脚本 `call` 不会将它转换为 Error。宿主捕获后可以继续调用 VM。运行中的 CFunction 通过 `VM::call_from_c_function` 回调脚本时，若回调抛出 C++ 异常，该接口先恢复当前 CFunction 帧并移除临时 callable/参数/结果区，再重新抛出；CFunction 可以自行捕获并继续执行。

创建 CFunction Value 并注册为 global：

```cpp
vm.define_global("native_add", vm.make_c_function(native_add, 2));
```

`make_c_function` 的第二个参数是 `arity`，表示固定参数槽的数量。它不是严格的实参数量限制：

- 少传参数时，VM 把 `local[argument_count..arity)` 补成 `null`；
- 多传参数时，VM 不截断参数，多出的值仍在后续 local 中；
- 若函数必须严格接收指定数量的参数，应自行检查 `vm.current_thread()->argument_count()`。

global 必须在编译引用它的脚本之前注册。编译器按 `local -> upvalue -> global` 查找名字，编译时不存在的 global 会被视为未定义名称。

## 2. 固定参数

下面的 `native_add` 严格接收两个整数并返回一个整数：

```cpp
#include "alang/vm.h"

#include <cstdint>

namespace {

int native_add(alang::VM& vm) {
    if (vm.current_thread()->argument_count() != 2) {
        vm.current_thread()->set_error("native_add expects exactly 2 arguments");
        return 0;
    }

    const alang::Value left = vm.current_thread()->stack.local(0);
    const alang::Value right = vm.current_thread()->stack.local(1);
    if (!left.is_int() || !right.is_int()) {
        vm.current_thread()->set_error("native_add arguments must be int");
        return 0;
    }

    vm.current_thread()->stack.set_local(0, alang::Value(left.as_int() + right.as_int()));
    return 1;
}

} // namespace

void register_native_math(alang::VM& vm) {
    vm.define_global("native_add", vm.make_c_function(native_add, 2));
}
```

脚本调用与普通函数相同：

```alang
var result = native_add(20, 22)
print(result)
```

如果想沿用语言函数的宽松绑定规则，可以不检查参数数量，只检查参数槽的类型。例如注册时指定 `arity = 2`，调用 `function(1)` 时 `local(1)` 已经是 `null`；调用 `function(1, 2, 3)` 时第三个参数仍位于 `local(2)`，函数可以选择忽略它。

## 3. 变参

CFunction 不需要额外声明 `...`。它始终可以通过 `vm.current_thread()->argument_count()` 遍历本次调用的全部实参。纯变参函数通常注册为 `arity = 0`：

```cpp
#include "alang/vm.h"

#include <cstdint>

namespace {

int native_sum(alang::VM& vm) {
    std::int64_t result = 0;
    for (std::size_t i = 0; i < vm.current_thread()->argument_count(); ++i) {
        const alang::Value value = vm.current_thread()->stack.local(static_cast<int>(i));
        if (!value.is_int()) {
            vm.current_thread()->set_error("native_sum arguments must be int");
            return 0;
        }
        result += value.as_int();
    }

    vm.current_thread()->stack.set_local(0, alang::Value(result));
    return 1;
}

} // namespace

void register_native_sum(alang::VM& vm) {
    vm.define_global("native_sum", vm.make_c_function(native_sum, 0));
}
```

脚本可以直接传入任意数量的参数，也可以把字节码函数收到的 `...` 展开给 CFunction：

```alang
print(native_sum())
print(native_sum(1, 2, 3, 4))

fun sum_all(...) {
    return native_sum(...)
}

print(sum_all(10, 20, 30))
```

固定前缀参数与额外参数也可以共存。例如注册 `arity = 1` 后，将 `local(0)` 作为固定参数，再遍历从 `1` 到 `vm.current_thread()->argument_count()` 的半开区间作为其余参数。此时仍要先处理 `argument_count() == 0` 的情况；`local(0)` 虽然会被补为 `null`，但它不是实际传入的参数。

## 4. 多返回值

CFunction 将结果写入连续 local，并返回结果数量。以下函数返回商和余数：

```cpp
#include "alang/vm.h"

#include <cstdint>

namespace {

int native_divmod(alang::VM& vm) {
    if (vm.current_thread()->argument_count() != 2) {
        vm.current_thread()->set_error("native_divmod expects exactly 2 arguments");
        return 0;
    }

    const alang::Value left = vm.current_thread()->stack.local(0);
    const alang::Value right = vm.current_thread()->stack.local(1);
    if (!left.is_int() || !right.is_int()) {
        vm.current_thread()->set_error("native_divmod arguments must be int");
        return 0;
    }
    if (right.as_int() == 0) {
        vm.current_thread()->set_error("native_divmod division by zero");
        return 0;
    }

    const std::int64_t quotient = left.as_int() / right.as_int();
    const std::int64_t remainder = left.as_int() % right.as_int();
    vm.current_thread()->stack.set_local(0, alang::Value(quotient));
    vm.current_thread()->stack.set_local(1, alang::Value(remainder));
    return 2;
}

} // namespace

void register_native_divmod(alang::VM& vm) {
    vm.define_global("native_divmod", vm.make_c_function(native_divmod, 2));
}
```

脚本可在多值上下文中接收两个结果：

```alang
var quotient, remainder = native_divmod(17, 5)
print(quotient)
print(remainder)
```

返回值数量仍采用语言统一的多值规则：

- 单值上下文只保留第一个结果；
- 左侧目标少于返回值时，丢弃多出的结果；
- 左侧目标多于返回值时，缺少的部分补 `null`；
- 返回 `0` 时，单值上下文最终得到 `null`。

写返回槽会覆盖原参数槽。因此必须先把后面仍要使用的参数复制到局部 `Value` 或 C++ 基本值中，再从 `local(0)` 开始写结果。不要先写 `local(0)`，之后又尝试从它读取第一个参数。

## 5. 一次注册多个函数

扩展通常提供一个公开注册入口，宿主创建 VM 后调用一次：

```cpp
// native_math.h
#pragma once

namespace alang {
struct VM;
}

void register_native_math(alang::VM& vm);
```

```cpp
// native_math.cpp
#include "native_math.h"
#include "alang/vm.h"

// native_add、native_sum 和 native_divmod 的定义见上文。

void register_native_math(alang::VM& vm) {
    vm.define_global("native_add", vm.make_c_function(native_add, 2));
    vm.define_global("native_sum", vm.make_c_function(native_sum, 0));
    vm.define_global("native_divmod", vm.make_c_function(native_divmod, 2));
}
```

宿主的初始化顺序：

```cpp
alang::VM vm;
register_native_math(vm); // 必须早于 compile

alang::Compiler compiler(vm);
const int chunk_slot = compiler.compile(program);
if (chunk_slot >= 0) {
    vm.call(chunk_slot);
}
```

`define_global` 保存的是 `Value`，所以除了函数，还可以用同样的方式注入字符串、数字、Class 或 Object。

## 6. 注册为 Class 静态函数或实例 method

CFunction 也可以放入 Class。静态函数只是一个值为 CFunction 的 Class field，调用时不传入 Class：

```cpp
alang::Value callable = vm.make_c_function(native_create, 0);
class_value.set_field("create", callable);
```

于是脚本可写：

```alang
var object = NativeClass.create(1, 2, 3)
```

实例 method 需要注册到方法表：

```cpp
alang::Value callable = vm.make_c_function(native_push, 2);
class_value.set_method("push", callable.as_closure());
```

method 的运行时参数布局与字节码 method 相同：

- `local(0)` 是 receiver，对应脚本 method 声明的第一个显式形参；
- `local(1)` 起是调用处写出的参数；
- `vm.current_thread()->argument_count()` 包含 receiver；
- `arity` 也包含 receiver，因此除 receiver 外再接收一个参数的 method 应注册为 `arity = 2`。

例如 `object.push(value)` 对应 `local(0) == object`、`local(1) == value`。Class 静态字段函数 `NativeClass.create(...)` 不接收 receiver，其布局与 global CFunction 相同。CFunction 没有脚本源码形参名，但 ABI 与 `fun push(self, value)` 完全一致。

### 6.1 有状态 CFunction closure

需要让多个 CFunction 实例共享同一入口但各自保存状态时，可以使用带 captures 的 `make_c_function` 重载。捕获值会复制进 GC 管理的 closed upvalue；调用期间通过 `current_closure` 访问：

```cpp
int next(alang::VM& vm) {
    alang::ClosureObject* closure = vm.current_thread()->current_closure();
    alang::Value state = vm.read_upvalue(*closure->upvalues[0]);
    vm.current_thread()->stack.set_local(0, state);
    vm.write_upvalue(*closure->upvalues[0], alang::Value(state.as_int() + 1));
    return 1;
}

alang::Value captures[] = {alang::Value(std::int64_t{0})};
alang::Value iterator = vm.make_c_function(next, 0, captures, 1);
```

closure 会追踪所有 upvalue，因此捕获的 Object、String、Array 等对象保持 GC 可达。Array 的原生 `__iter` 用两个捕获值分别保存 Array 与当前下标；每次调用 `__iter` 都得到独立状态。

## 7. 栈和 GC 安全

编写扩展时还要遵守以下约束：

1. 参数已经位于 VM 栈中，是 GC 根；`stack.local(index)` 只允许读取 `index < top` 的现有槽，不会为了越界读取而扩容或补 `null`。
2. `stack.set_local()` 可写返回槽，并可能让底层连续存储扩容。值栈只扩容、不自动收缩，但任何扩容仍会搬迁连续存储，因此扩展不应长期保存指向栈槽的 `Value&` 或指针；需要跨栈写操作使用的参数应按值复制。
3. 所有 `Object` 派生对象必须通过 `vm.allocate<T>(...)` 创建，不能直接使用普通 `new` 交给脚本。
4. 新 GC 对象在写入 VM 栈、global、Class field 或其他已追踪对象之前还不是根。如果它创建完成后还要继续进行可能触发 GC 的分配，应使用临时根：

```cpp
alang::Value value = alang::Value::from_instance(vm.allocate<MyObject>(class_value));
auto root = vm.gc.root(value);

// 这里可以继续调用 vm.allocate<T>() 或 vm.make_c_function()。
// 构建完成后将 value 写入栈或其他 GC 可达位置。
vm.current_thread()->stack.set_local(0, value);
return 1;
```

`RootGuard` 离开作用域后自动解除临时根。若对象分配后立刻写入返回槽，且中间没有其他 GC 分配，则通常不需要临时根。

## 8. 快速检查表

- 函数签名是 `int function(alang::VM& vm)`。
- 在编译脚本前完成 global 或 Class 注册。
- 用 `vm.current_thread()->argument_count()` 判断真实实参数量。
- 用 `arity` 指定自动补 `null` 的固定槽数量，不把它当作严格检查。
- 从 `vm.current_thread()->stack.local(0)` 起读取 global/静态函数参数。
- method 从 `local(0)` 读取 receiver，从 `local(1)` 起读取调用处写出的参数。
- 写返回值前复制仍需使用的输入。
- 返回值写入连续 local，C++ 返回结果数量。
- 出错时调用 `vm.current_thread()->set_error(...)` 并返回 `0`。
- GC 对象使用 `vm.allocate<T>()`，跨后续分配时使用 `vm.gc.root(...)`。
