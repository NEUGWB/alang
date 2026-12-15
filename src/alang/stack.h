#pragma once

#include "alang/slot_buffer.h"
#include "alang/value.h"

namespace alang {

// A contiguous Value stack with separate logical size and allocation
// capacity. Value is trivially copyable and destructible, so changing top does
// not construct, clear, or destroy slots.
class Stack {
    using Storage = SlotBuffer<Value, 256>;

public:
    using iterator = Storage::iterator;
    using const_iterator = Storage::const_iterator;
    using reverse_iterator = Storage::reverse_iterator;
    using const_reverse_iterator = Storage::const_reverse_iterator;

    int fp{0};

    Stack() = default;
    Stack(const Stack&) = delete;
    Stack& operator=(const Stack&) = delete;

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

    int size() const noexcept { return storage.size(); }
    int capacity() const noexcept { return storage.capacity(); }
    bool empty() const noexcept { return storage.empty(); }

    // Logical shrinking only moves top. Capacity is retained for later calls.
    void truncate(int size);
    void erase(int first, int last);

    iterator begin() noexcept { return storage.begin(); }
    const_iterator begin() const noexcept { return storage.begin(); }
    const_iterator cbegin() const noexcept { return storage.cbegin(); }
    iterator end() noexcept { return storage.end(); }
    const_iterator end() const noexcept { return storage.end(); }
    const_iterator cend() const noexcept { return storage.cend(); }
    reverse_iterator rbegin() noexcept { return storage.rbegin(); }
    const_reverse_iterator rbegin() const noexcept { return storage.rbegin(); }
    reverse_iterator rend() noexcept { return storage.rend(); }
    const_reverse_iterator rend() const noexcept { return storage.rend(); }

private:
    friend struct VM;

    Storage storage;

    int absolute_local_index(int index) const;
    void initialize_null(int first, int last) noexcept;
    void write_unchecked(int index, const Value& value) noexcept;
    void write_int_unchecked(int index, std::int64_t value) noexcept;

    // Compiler-produced bytecode is trusted, so VM register accesses are
    // intentionally unchecked. Extensions use the checked public interface.
    Value& _local(int index) noexcept { return _at(fp + index); }
    const Value& _local(int index) const noexcept { return _at(fp + index); }
    Value& _at(int index) noexcept { return storage.data()[index]; }
    const Value& _at(int index) const noexcept { return storage.data()[index]; }
    void _set_local(int index, const Value& value) noexcept { _set_at(fp + index, value); }
    void _set_local_int(int index, std::int64_t value) noexcept { write_int_unchecked(fp + index, value); }
    void _set_at(int index, const Value& value) noexcept { write_unchecked(index, value); }
    void _set_top(int size) noexcept;
};

} // namespace alang
