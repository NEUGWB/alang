#pragma once

#include "alang/slot_buffer_object.h"

#include <cstddef>

namespace alang {

inline constexpr char ARRAY_GLOBAL_NAME[] = "array";

struct ArrayObject;

// Vector-like view over a GC-owned, fixed-capacity buffer. This view itself
// does not own memory; replacing its buffer releases the old allocation.
class ArrayElements {
public:
    ArrayElements(VM& vm, ArrayObject* owner) noexcept : vm(vm), owner(owner) {}
    ArrayElements(const ArrayElements&) = delete;
    ArrayElements& operator=(const ArrayElements&) = delete;

    std::size_t size() const noexcept { return buffer == nullptr ? 0 : buffer->size; }
    std::size_t capacity() const noexcept { return buffer == nullptr ? 0 : buffer->capacity; }
    bool empty() const noexcept { return size() == 0; }

    Value& operator[](std::size_t index) noexcept;
    const Value& operator[](std::size_t index) const noexcept;
    Value& at(std::size_t index);
    const Value& at(std::size_t index) const;
    Value& back() noexcept;
    const Value& back() const noexcept;

    Value* begin() noexcept { return buffer == nullptr ? nullptr : buffer->data(); }
    const Value* begin() const noexcept { return buffer == nullptr ? nullptr : buffer->data(); }
    Value* end() noexcept { return buffer == nullptr ? nullptr : buffer->data() + buffer->size; }
    const Value* end() const noexcept { return buffer == nullptr ? nullptr : buffer->data() + buffer->size; }

    void reserve(std::size_t capacity);
    void push_back(Value value);
    void pop_back() noexcept;
    void resize(std::size_t size, Value fill);
    void clear() noexcept;
    void insert(std::size_t index, Value value);
    void erase(std::size_t first, std::size_t last) noexcept;
    void assign(const ArrayElements& source);
    void swap(ArrayElements& other) noexcept;

    SlotBufferObject<Value>* storage() const noexcept { return buffer; }

private:
    void replace_buffer(std::size_t capacity, std::size_t copy_count);

    VM& vm;
    ArrayObject* owner;
    SlotBufferObject<Value>* buffer{nullptr};
};

// Native arrays participate in ordinary Object member dispatch. Their Value
// capacity is included in the GC accounting via SlotBufferObject.
struct ArrayObject final : ObjectInstance {
    ArrayElements elements;

    ArrayObject(VM& vm, ClassObject* source) : ObjectInstance(source), elements(vm, this) {}

    void push(const Value& value);

    const Value& at(std::size_t index) const { return elements.at(index); }

    void set(std::size_t index, const Value& value);

    void resize(std::size_t size);

    void clear() noexcept;

    void trace(GarbageCollector& collector) override;
};

// Installed by VM construction. Calling again is harmless for existing hosts.
void register_array(VM& vm);

// Root the returned Value before another VM allocation.
Value make_array(VM& vm);
ArrayObject* as_array(const Value& value) noexcept;

} // namespace alang
