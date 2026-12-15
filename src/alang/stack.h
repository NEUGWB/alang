#pragma once

#include "alang/value.h"

#include <iterator>

namespace alang {

// A contiguous Value stack with separate logical size and allocation
// capacity. Value is trivially copyable and destructible, so changing top does
// not construct, clear, or destroy slots.
class Stack {
public:
    using iterator = Value*;
    using const_iterator = const Value*;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    int fp{0};

    Stack() = default;
    Stack(const Stack&) = delete;
    Stack& operator=(const Stack&) = delete;
    ~Stack();

    // Ensure allocation for index without changing top or initializing it.
    void ensure(int index);
    void reserve(int required_capacity);

    // Public reads never grow the stack. They are suitable for extension C
    // functions, where reading outside the current frame is an error.
    Value& local(int index);
    const Value& local(int index) const;
    Value& at(int index);
    const Value& at(int index) const;

    void set_local(int index, const Value& value);
    void set_at(int index, const Value& value);
    void push(const Value& value);

    int size() const noexcept { return top; }
    int capacity() const noexcept { return allocated; }
    bool empty() const noexcept { return top == 0; }

    // Logical shrinking only moves top. Capacity is retained for later calls.
    void truncate(int size);
    void erase(int first, int last);

    // Called after GC when a stack is substantially over-allocated. Failure
    // to obtain a smaller buffer simply leaves the current allocation intact.
    void shrink_if_sparse() noexcept;

    iterator begin() noexcept { return slots; }
    const_iterator begin() const noexcept { return slots; }
    const_iterator cbegin() const noexcept { return slots; }
    iterator end() noexcept { return top == 0 ? slots : slots + top; }
    const_iterator end() const noexcept { return top == 0 ? slots : slots + top; }
    const_iterator cend() const noexcept { return top == 0 ? slots : slots + top; }
    reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
    reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }

private:
    friend struct VM;

    Value* slots{nullptr};
    int top{0};
    int constructed{0};
    int allocated{0};

    int absolute_local_index(int index) const;
    void store(int index, const Value& value) noexcept;
    void write_unchecked(int index, const Value& value) noexcept;
    void write_int_unchecked(int index, std::int64_t value) noexcept;

    // Compiler-produced bytecode is trusted, so VM register accesses are
    // intentionally unchecked. Extensions use the checked public interface.
    Value& _local(int index) noexcept;
    const Value& _local(int index) const noexcept;
    Value& _at(int index) noexcept;
    const Value& _at(int index) const noexcept;
    void _set_local(int index, const Value& value) noexcept;
    void _set_local_int(int index, std::int64_t value) noexcept;
    void _set_at(int index, const Value& value) noexcept;
};

inline Value& Stack::_local(int index) noexcept { return _at(fp + index); }

inline const Value& Stack::_local(int index) const noexcept { return _at(fp + index); }

inline Value& Stack::_at(int index) noexcept { return slots[index]; }

inline const Value& Stack::_at(int index) const noexcept { return slots[index]; }

inline void Stack::_set_local(int index, const Value& value) noexcept { _set_at(fp + index, value); }

inline void Stack::_set_local_int(int index, std::int64_t value) noexcept { write_int_unchecked(fp + index, value); }

inline void Stack::_set_at(int index, const Value& value) noexcept { write_unchecked(index, value); }

} // namespace alang
