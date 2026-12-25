# 内存与 GC 分配方式

本文记录当前实现的内存布局与生命周期。这里的“计入 GC”是指分配大小会进入 `GarbageCollector::allocated_bytes()` 并参与收集阈值判断，不等于进程的总内存占用。

## Value、可达性与临时根

脚本值由 16 字节的 `Value` 表示。Null、Bool、Int、Float 和短字符串直接存于值内；长字符串、函数、Class 和对象等值保存 GC 对象指针。复制 `Value` 只复制值，不增加引用计数，也不会自动成为 GC 根。GC 从 VM 栈与调用帧、global、模块缓存、活动 Thread、宿主持久根、活动 `CallResult` 和显式临时根出发，通过对象的 `trace()` 追踪引用，因此可以回收不可达的循环引用。

宿主或原生函数创建对象后，如果在把它放入上述可达位置之前还会进行可能触发 GC 的分配，须使用 `vm.gc.root(value)` 或 `vm.gc.root(object)` 临时保活。对于已有的连续 `Value` 数组，可用 `vm.gc.root(values, count)` 一次保护，无须先复制到 `Object*` 容器。原生对象若保存其他 GC 值，应在 `trace()` 中标记这些引用；容器中存储 `Value` 时，必须只扫描已经初始化的元素。

## 分配布局

| 用途 | 当前布局 | 生命周期 |
| --- | --- | --- |
| 普通 Class、Object、Thread、Error 等 | `vm.allocate<T>()` 分配对象本体；动态 `fields` / `methods` 由 `ValueMap` 的 `SlotBufferObject<ValueMapEntry>` 保存 | 本体不可达时由 GC 回收；扩容时旧 bucket 可提前释放 |
| 长字符串、Closure、`CompiledUnit` | `vm.allocate_extra<T>()` 把定长尾随数据与对象放在同一块 GC 内存；`CompiledUnitBuilder` 只是编译期临时结构 | 所属对象不可达时回收整块；代码由可达 Closure 等间接保活 |
| Array、Bytes | 对象本体与 `SlotBufferObject<Value>` / `SlotBufferObject<uint8_t>` 分开分配；缓冲区的整个 capacity 计入 GC | 扩容、缩容或清空时可提前释放旧缓冲区，否则随 GC 回收 |
| 模块缓存 | 复用 `ValueMap`：路径字符串为键，多返回值缓冲区以内部 GC 值保存；`null` 表示缓存了零返回值 | VM 存活期间保留成功导入的路径及结果；扩容时旧 bucket 可提前释放 |
| `CallResult` | C++ 结果值保存在 `CallResult` 中；只有其中的 GC 对象指针会复制进一个带尾随数组的 `CallResultObject` | 活动结果是 GC 根；`CallResult` 析构时摘根并立即释放该对象 |
| Error 调用栈快照 | `ErrorObject` 与 `SlotBufferObject<ErrorFrame>` 分开分配 | 快照随 Error 保留，由 GC 回收 |
| 对象字段迭代、目录迭代 | `FieldIterator` / `DirectoryEntriesObject` 保存独立的 `SlotBufferObject<Value>` 快照 | 迭代耗尽时提前释放快照；状态对象稍后由 GC 回收 |
| Thread 的值栈与调用帧 | `SlotBuffer` 自行管理连续内存，保留容量以供后续调用复用 | 随 Thread 析构释放，容量不计入 GC 字节阈值 |

`CompiledUnit` 的运行时函数描述符、字节码、行号、常量和名称等都放在计算过大小的一块 GC 分配中，不再为这些表保留运行时 `vector`。其中可能逃逸的字符串按需生成 GC `StringObject`，由单元的追踪逻辑保活。

## 可替换的 GC 缓冲区

`SlotBufferObject<T>` 是固定 capacity、可变逻辑 size 的 GC 对象。`Value` 元素由缓冲区追踪，字节元素没有 GC 引用，`ErrorFrame` 则追踪其中的来源和函数名。对象创建时即进入 `GCLinkedObject` 双向链表；即使从不手动释放，它也会在不可达后被正常 GC 回收。

需要替换缓冲区时，先分配并填好新缓冲区，再让 owner 指向它，最后调用 `release_linked` 摘除并释放旧缓冲区；若旧缓冲区仍有显式根，释放会留给 GC。每个 linked 对象记录自己的显式根数量，`release_linked` 直接检查计数；GC 标记时扫描 linked 链表，将根计数非零的对象标记为存活。临时 `RootGuard` 和宿主持有的 `CallResult` 都使用这一计数。该接口只适用于已确认没有其他实际持有者的 linked 对象，不能当作通用的 `delete`。普通对象仍由 GC 的指针数组跟踪，不在双向链表内。

两个分配不一定值得合并：

- `ErrorObject` 可以先由宿主创建、以后才被 `raise`，届时才知道并记录调用栈；重复抛出还要保持同一 Error 的身份，不能给已有对象原地追加尾随空间。
- `FieldIterator` 创建时已知字段数量，可以合并快照和状态，但那会让耗尽后的快照一直占内存，直到整个迭代器被 GC 回收。
- `DirectoryEntriesObject` 在遍历前不知道条目数量。为了精确一次分配而遍历两次，会增加文件系统访问，也无法保证两次看到相同目录。现实现按需扩容，并在迭代耗尽时释放条目缓冲区。

## GC 计量的边界

GC 为每个被跟踪的对象记录实际分配大小，包含 `allocate_extra` 的尾随空间及 `SlotBufferObject` 的 capacity。分配可能触发标记—清扫；收集后阈值按存活量逐步倍增或减半，避免一次收缩过多。

这仍不是完整堆统计：fields/methods 和模块缓存的 bucket 已纳入 GC，但 Thread 的 `SlotBuffer` 容量、宿主 `CallResult::values()` 和编译期间的临时容器仍未计入上述 GC 字节数。不要把当前的 `allocated_bytes()` 解读为 RSS。
