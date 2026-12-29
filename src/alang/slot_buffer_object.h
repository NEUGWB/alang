#pragma once

#include "alang/gc.h"

#include <cassert>
#include <cstddef>
#include <limits>
#include <new>
#include <type_traits>

namespace alang {

template <typename T> struct SlotBufferTrace {
    static constexpr bool supported = std::is_arithmetic<T>::value || std::is_enum<T>::value;

    static void mark(GarbageCollector&, const T&) noexcept {}
};

template <typename T> struct SlotBufferTraceMode {
    static constexpr bool weak_keys = false;
    static constexpr bool weak_values = false;
};

template <> struct SlotBufferTraceMode<ValueMapEntry> {
    bool weak_keys{false};
    bool weak_values{false};
};

template <> struct SlotBufferTrace<Value> {
    static constexpr bool supported = true;

    static void mark(GarbageCollector& collector, const Value& value) { collector.mark(value); }
};

template <> struct SlotBufferTrace<ValueMapEntry> {
    static constexpr bool supported = true;

    static void mark(GarbageCollector& collector, const ValueMapEntry& entry, bool weak_keys, bool weak_values) {
        if (entry.state == 1) {
            if (!weak_keys || entry.first.is_string()) {
                collector.mark(entry.first);
            }
            if ((!weak_keys && !weak_values) || entry.second.is_string()) {
                collector.mark(entry.second);
            }
        }
    }
};

// A fixed-capacity buffer whose entire allocation is charged to GC. Owners
// replace it on growth or shrink and release the old buffer immediately;
// only elements below size are live. Value buffers trace their elements,
// while plain byte buffers have no references.
template <typename T> struct SlotBufferObject final : GCLinkedObject, SlotBufferTraceMode<T> {
    static_assert(std::is_trivially_copyable<T>::value, "GC slot buffers require byte-movable elements");
    static_assert(std::is_trivially_destructible<T>::value, "GC slot buffers require trivial element destruction");
    static_assert(SlotBufferTrace<T>::supported,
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

    T* data() noexcept { return values; }
    const T* data() const noexcept { return values; }

    void push_back(const T& value) {
        assert(size < capacity);
        if (size == 0) {
            values[0] = value;
        } else {
            ::new (static_cast<void*>(values + size)) T(value);
        }
        ++size;
    }

    void trace(GarbageCollector& collector) override {
        for (std::size_t index = 0; index < size; ++index) {
            if constexpr (std::is_same<T, ValueMapEntry>::value) {
                SlotBufferTrace<T>::mark(collector, values[index], this->weak_keys, this->weak_values);
            } else {
                SlotBufferTrace<T>::mark(collector, values[index]);
            }
        }
    }
};

} // namespace alang
