#pragma once

#include "alang/value.h"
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

    ~Stack() = default;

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

    // 安全赋值：扩容前先复制输入，避免输入引用因 vector 扩容而失效。
    void set_local(int n, const Value& v) {
        // 扩容可能导致 v 所引用的 slots 元素失效，因此必须先复制。
        Value copy = v;
        local(n) = copy;
    }

    // 原始下标访问（用于读写帧头里的返回地址/旧帧指针）
    Value& at(int idx) {
        ensure(idx);
        return slots[idx];
    }

    void set_at(int idx, const Value& v) {
        Value copy = v;
        at(idx) = copy;
    }

    void push(const Value& v) { slots.push_back(v); }

    int size() const { return (int)slots.size(); }

    // 截断到指定大小（RET 时弹出整个被调帧）
    void truncate(int sz) { slots.resize(sz); }
};

} // namespace alang
