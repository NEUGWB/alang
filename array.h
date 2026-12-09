#pragma once

#include "vm.h"

#include <cstddef>
#include <vector>

namespace alang {

inline constexpr char ARRAY_GLOBAL_NAME[] = "array";

// Native arrays participate in ordinary Object member dispatch while keeping
// their element storage in the host runtime.
struct ArrayObject final : ObjectInstance {
    std::vector<Value> elements;

    explicit ArrayObject(ClassObject* source) : ObjectInstance(source) {}

    ~ArrayObject() override;

    void push(const Value& value);

    void set(std::size_t index, const Value& value);

    void resize(std::size_t size);

    void clear() noexcept;
};

void register_array(VM& vm);

} // namespace alang
