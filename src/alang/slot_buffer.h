#pragma once

#include <cassert>
#include <cstring>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace alang {

// A contiguous buffer for byte-movable slot types. Capacity and logical size
// are independent: reducing size never destroys slots or releases allocation,
// so the same storage can be reused by stacks with frequent push/pop cycles.
template <typename T, int MinimumCapacity> class SlotBuffer {
    static_assert(MinimumCapacity > 0, "SlotBuffer requires a positive minimum capacity");
    static_assert(noexcept(T()), "SlotBuffer requires no-throw default construction");
    static_assert(std::is_trivially_copyable<T>::value, "SlotBuffer requires trivially copyable slots");
    static_assert(std::is_trivially_destructible<T>::value, "SlotBuffer requires trivially destructible slots");
    static_assert(std::is_nothrow_copy_constructible<T>::value, "SlotBuffer requires no-throw slot copies");
    static_assert(std::is_nothrow_copy_assignable<T>::value, "SlotBuffer requires no-throw slot assignment");

public:
    using iterator = T*;
    using const_iterator = const T*;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    SlotBuffer() = default;
    SlotBuffer(const SlotBuffer&) = delete;
    SlotBuffer& operator=(const SlotBuffer&) = delete;
    ~SlotBuffer() { delete[] slots; }

    int size() const noexcept { return top; }
    int capacity() const noexcept { return allocated; }
    bool empty() const noexcept { return top == 0; }

    T* data() noexcept { return slots; }
    const T* data() const noexcept { return slots; }

    T& operator[](std::size_t index) noexcept {
        assert(index < static_cast<std::size_t>(top));
        return slots[index];
    }

    const T& operator[](std::size_t index) const noexcept {
        assert(index < static_cast<std::size_t>(top));
        return slots[index];
    }

    T& back() noexcept {
        assert(top > 0);
        return slots[top - 1];
    }

    const T& back() const noexcept {
        assert(top > 0);
        return slots[top - 1];
    }

    void reserve(int required_capacity) {
        if (required_capacity < 0) {
            throw std::out_of_range("negative slot capacity");
        }
        if (required_capacity <= allocated) {
            return;
        }

        int next = allocated == 0 ? MinimumCapacity : allocated;
        while (next < required_capacity) {
            if (next > std::numeric_limits<int>::max() / 2) {
                next = required_capacity;
                break;
            }
            next *= 2;
        }

        T* replacement = new T[static_cast<std::size_t>(next)];
        if (top != 0) {
            std::memcpy(replacement, slots, static_cast<std::size_t>(top) * sizeof(T));
        }
        delete[] slots;
        slots = replacement;
        allocated = next;
    }

    void push_back(T value) {
        // Passing by value preserves a source slot that reserve() may move.
        reserve(top + 1);
        slots[top++] = value;
    }

    void pop_back() noexcept {
        assert(top > 0);
        --top;
    }

    void clear() noexcept { top = 0; }

    void truncate(int size) {
        if (size < 0 || size > top) {
            throw std::out_of_range("invalid slot buffer size");
        }
        top = size;
    }

    void erase(int first, int last) {
        if (first < 0 || first > last || last > top) {
            throw std::out_of_range("invalid slot buffer erase range");
        }
        const int removed = last - first;
        if (removed == 0) {
            return;
        }
        std::memmove(slots + first, slots + last, static_cast<std::size_t>(top - last) * sizeof(T));
        top -= removed;
    }

    // The caller must reserve enough capacity and establish valid slot values
    // before exposing a larger size.
    void set_size_unchecked(int size) noexcept {
        assert(size >= 0 && size <= allocated);
        top = size;
    }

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
    T* slots{nullptr};
    int top{0};
    int allocated{0};
};

} // namespace alang
