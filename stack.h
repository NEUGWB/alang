#pragma once

#include "value.h"
#include <vector>

namespace alang {

// ============================================================================
// 运行时栈
// 单一栈同时承担两件事：
//   1. 存放各调用帧的局部变量
//   2. 存放调用帧的元信息（返回地址、旧帧指针）
//
// 帧布局（从栈底到栈顶）：
//   [ ... 旧帧局部变量 ... | 返回地址 | 旧帧指针 | local0 | local1 | ... ]
//                                                ^
//                                                fp
//
// 约定：
//   - 局部变量 n 位于 slots[fp + n]
//   - 返回地址位于 slots[fp - 2]
//   - 旧帧指针位于 slots[fp - 1]
//   - 宿主空闲时 fp = 0；Compiler 生成的顶层 chunk 也通过普通调用帧执行
//   - HALT 仅保留给手写字节码，chunk 使用 ReturnValue 返回宿主
// ============================================================================
struct Stack {
    std::vector<Value> slots;
    int fp = 0; // 帧指针：当前帧第一个局部变量在 slots 中的下标

    Stack() = default;
    Stack(const Stack&) = delete;
    Stack& operator=(const Stack&) = delete;

    ~Stack() {
        for (Value& value : slots) {
            value.release();
        }
    }

    // 确保下标 idx 可达，不足部分补 null
    void ensure(int idx) {
        while ((int)slots.size() <= idx) {
            slots.push_back(Value::null());
        }
    }

    // 访问当前帧的第 n 个局部变量
    Value& local(int n) {
        int idx = fp + n;
        ensure(idx);
        return slots[idx];
    }

    // 安全赋值：先释放旧值，再保留新值（自动处理堆对象引用计数）
    // 对自赋值（local[n] = local[n]）也安全：先 retain 新值再 release 旧值
    void set_local(int n, const Value& v) {
        Value copy = v.retain_copy(); // 新值引用计数 +1
        // 扩容可能导致 v 所引用的 slots 元素失效，因此必须先复制。
        Value& slot = local(n);
        slot.release();               // 旧值引用计数 -1（可能销毁）
        slot = copy;                  // 位拷贝
    }

    // 原始下标访问（用于读写帧头里的返回地址/旧帧指针）
    Value& at(int idx) {
        ensure(idx);
        return slots[idx];
    }

    void set_at(int idx, const Value& v) {
        Value copy = v.retain_copy();
        Value& slot = at(idx);
        slot.release();
        slot = copy;
    }

    void push(const Value& v) {
        Value copy = v.retain_copy();
        try {
            slots.push_back(copy);
        } catch (...) {
            copy.release();
            throw;
        }
    }

    int size() const { return (int)slots.size(); }

    // 截断到指定大小（RET 时弹出整个被调帧）
    void truncate(int sz) {
        // 释放被丢弃槽位持有的堆对象引用
        for (int i = sz; i < (int)slots.size(); ++i) {
            slots[i].release();
        }
        slots.resize(sz);
    }
};

} // namespace alang
