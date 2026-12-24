#pragma once

#include "alang/gc.h"

#include <cstddef>
#include <limits>
#include <new>
#include <type_traits>

namespace alang {

// A fixed-capacity buffer whose entire allocation is charged to GC. Owners
// replace this object on growth; only elements below size are live. Value
// buffers trace their elements, while plain byte buffers have no references.
template <typename T> struct SlotBufferObject final : Object {
    static_assert(std::is_trivially_copyable<T>::value, "GC slot buffers require byte-movable elements");
    static_assert(std::is_trivially_destructible<T>::value, "GC slot buffers require trivial element destruction");
    static_assert(std::is_same<T, Value>::value || std::is_arithmetic<T>::value || std::is_enum<T>::value,
        "GC slot buffers need an explicit trace policy for reference-bearing elements");

    std::size_t size{0};
    std::size_t capacity;
    T values[1];

    explicit SlotBufferObject(std::size_t capacity) noexcept : capacity(capacity) {}

    static std::size_t extra_size(std::size_t capacity) {
        if (capacity == 0 || capacity > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_array_new_length();
        }
        return (capacity - 1) * sizeof(T);
    }

    static void* operator new(std::size_t size, std::size_t extra_size) { return ::operator new(size + extra_size); }
    static void operator delete(void* pointer) noexcept { ::operator delete(pointer); }
    static void operator delete(void* pointer, std::size_t) noexcept { ::operator delete(pointer); }

    T* data() noexcept { return values; }
    const T* data() const noexcept { return values; }

    void trace(GarbageCollector& collector) override {
        if constexpr (std::is_same<T, Value>::value) {
            for (std::size_t index = 0; index < size; ++index) {
                collector.mark(values[index]);
            }
        }
    }
};

} // namespace alang
