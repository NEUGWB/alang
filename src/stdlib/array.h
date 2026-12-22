#pragma once

#include "alang/value.h"

#include <cstddef>
#include <vector>

namespace alang {

inline constexpr char ARRAY_GLOBAL_NAME[] = "array";

// Native arrays participate in ordinary Object member dispatch while keeping
// their element storage in the host runtime.
struct ArrayObject final : ObjectInstance {
    std::vector<Value> elements;

    explicit ArrayObject(ClassObject* source) : ObjectInstance(source) {}

    void push(const Value& value);

    const Value& at(std::size_t index) const { return elements.at(index); }

    void set(std::size_t index, const Value& value);

    void resize(std::size_t size);

    void clear() noexcept;

    void trace(GarbageCollector& collector) override;
};

void register_array(VM& vm);

// Requires register_array. Root the returned Value before another VM allocation.
Value make_array(VM& vm);
ArrayObject* as_array(const Value& value) noexcept;

} // namespace alang
