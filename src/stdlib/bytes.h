#pragma once

#include "alang/value.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace alang {

inline constexpr char BYTES_GLOBAL_NAME[] = "bytes";

enum class ByteOrder : std::uint8_t {
    Little = 0,
    Big = 1,
};

ByteOrder native_byte_order() noexcept;

// Mutable binary storage exposed through the ordinary native Object model.
// Its vector capacity is external to the GC object's accounted size, matching
// the current ArrayObject policy for STL-backed storage.
struct BytesObject final : ObjectInstance {
    std::vector<std::uint8_t> data;
    ByteOrder byte_order;

    BytesObject(ClassObject* source, std::size_t size, ByteOrder byte_order = native_byte_order())
        : ObjectInstance(source), data(size), byte_order(byte_order) {}
};

void register_bytes(VM& vm);

// Requires register_bytes. Root the returned Value before another VM allocation.
Value make_bytes(VM& vm, std::size_t size = 0, ByteOrder byte_order = native_byte_order());
BytesObject* as_bytes(const Value& value) noexcept;

} // namespace alang
