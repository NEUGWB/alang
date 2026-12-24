#pragma once

#include "alang/slot_buffer_object.h"

#include <cstddef>
#include <cstdint>

namespace alang {

inline constexpr char BYTES_GLOBAL_NAME[] = "bytes";

enum class ByteOrder : std::uint8_t {
    Little = 0,
    Big = 1,
};

ByteOrder native_byte_order() noexcept;

struct BytesObject;

// Vector-like view over GC-owned byte storage. Growth replaces the backing
// object, so the old allocation can be reclaimed at the next collection.
class ByteElements {
public:
    ByteElements(VM& vm, BytesObject* owner) noexcept : vm(vm), owner(owner) {}
    ByteElements(const ByteElements&) = delete;
    ByteElements& operator=(const ByteElements&) = delete;

    std::size_t size() const noexcept { return buffer == nullptr ? 0 : buffer->size; }
    std::size_t capacity() const noexcept { return buffer == nullptr ? 0 : buffer->capacity; }
    bool empty() const noexcept { return size() == 0; }
    std::uint8_t* data() noexcept { return buffer == nullptr ? nullptr : buffer->data(); }
    const std::uint8_t* data() const noexcept { return buffer == nullptr ? nullptr : buffer->data(); }
    std::uint8_t* begin() noexcept { return data(); }
    const std::uint8_t* begin() const noexcept { return data(); }
    std::uint8_t* end() noexcept { return data() == nullptr ? nullptr : data() + size(); }
    const std::uint8_t* end() const noexcept { return data() == nullptr ? nullptr : data() + size(); }
    std::uint8_t& operator[](std::size_t index) noexcept { return data()[index]; }
    const std::uint8_t& operator[](std::size_t index) const noexcept { return data()[index]; }

    void resize(std::size_t size);
    void clear() noexcept {
        if (buffer != nullptr) {
            buffer->size = 0;
        }
    }
    SlotBufferObject<std::uint8_t>* storage() const noexcept { return buffer; }

private:
    VM& vm;
    BytesObject* owner;
    SlotBufferObject<std::uint8_t>* buffer{nullptr};
};

// Mutable binary storage exposed through the ordinary native Object model.
// Its capacity is charged to GC through the backing buffer.
struct BytesObject final : ObjectInstance {
    ByteElements data;
    ByteOrder byte_order;

    BytesObject(VM& vm, ClassObject* source, ByteOrder byte_order = native_byte_order())
        : ObjectInstance(source), data(vm, this), byte_order(byte_order) {}

    void trace(GarbageCollector& collector) override;
};

void register_bytes(VM& vm);

// Requires register_bytes. Root the returned Value before another VM allocation.
Value make_bytes(VM& vm, std::size_t size = 0, ByteOrder byte_order = native_byte_order());
BytesObject* as_bytes(const Value& value) noexcept;

} // namespace alang
