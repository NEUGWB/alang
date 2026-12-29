#include "alang/value.h"

#include "alang/gc.h"
#include "alang/slot_buffer_object.h"

#include <limits>
#include <new>
#include <stdexcept>

namespace alang {

ValueMapEntry* ValueMap::data() const noexcept { return buckets == nullptr ? nullptr : buckets->data(); }

std::size_t ValueMap::capacity() const noexcept { return buckets == nullptr ? 0 : buckets->capacity; }

ValueMap::Iterator ValueMap::begin() const noexcept {
    ValueMapEntry* first = data();
    return Iterator(first, first == nullptr ? nullptr : first + capacity());
}

ValueMap::Iterator ValueMap::end() const noexcept {
    ValueMapEntry* first = data();
    return Iterator(first == nullptr ? nullptr : first + capacity(), first == nullptr ? nullptr : first + capacity());
}

std::size_t ValueMap::find_slot(const Value& key, std::size_t hash) const noexcept {
    const std::size_t length = capacity();
    if (length == 0) {
        return 0;
    }
    const ValueMapEntry* entries = data();
    std::size_t index = hash & (length - 1);
    for (std::size_t checked = 0; checked < length; ++checked) {
        const ValueMapEntry& entry = entries[index];
        if (entry.state == 0) {
            break;
        }
        if (entry.state == 1 && ValueEqual{}(entry.first, key)) {
            return index;
        }
        index = (index + 1) & (length - 1);
    }
    return length;
}

ValueMapEntry* ValueMap::find(const Value& key) noexcept {
    return find(key, ValueHash{}(key));
}

ValueMapEntry* ValueMap::find(const Value& key, std::size_t hash) noexcept {
    const std::size_t index = find_slot(key, hash);
    return index == capacity() ? nullptr : data() + index;
}

const ValueMapEntry* ValueMap::find(const Value& key) const noexcept {
    return const_cast<ValueMap*>(this)->find(key);
}

const ValueMapEntry* ValueMap::find(const Value& key, std::size_t hash) const noexcept {
    return const_cast<ValueMap*>(this)->find(key, hash);
}

ValueMapEntry* ValueMap::find(std::string_view key) noexcept {
    const std::size_t length = capacity();
    if (length == 0) {
        return nullptr;
    }
    ValueMapEntry* entries = data();
    std::size_t index = ValueHash{}(key) & (length - 1);
    for (std::size_t checked = 0; checked < length; ++checked) {
        ValueMapEntry& entry = entries[index];
        if (entry.state == 0) {
            break;
        }
        if (entry.state == 1 && entry.first.is_string() && entry.first.as_string_view() == key) {
            return &entry;
        }
        index = (index + 1) & (length - 1);
    }
    return nullptr;
}

const ValueMapEntry* ValueMap::find(std::string_view key) const noexcept {
    return const_cast<ValueMap*>(this)->find(key);
}

void ValueMap::rehash(std::size_t length) {
    if (collector == nullptr || length > std::numeric_limits<std::size_t>::max() / sizeof(ValueMapEntry)) {
        throw std::bad_array_new_length();
    }
    auto* replacement = collector->allocate_extra<SlotBufferObject<ValueMapEntry>>(
        SlotBufferObject<ValueMapEntry>::extra_size(length), length);
    replacement->weak_keys = weak_keys;
    replacement->weak_values = weak_values;
    for (std::size_t index = 0; index < length; ++index) {
        replacement->push_back(ValueMapEntry{});
    }
    SlotBufferObject<ValueMapEntry>* previous = buckets;
    if (previous != nullptr) {
        for (const ValueMapEntry& entry : *this) {
            std::size_t index = ValueHash{}(entry.first) & (length - 1);
            while (replacement->data()[index].state == 1) {
                index = (index + 1) & (length - 1);
            }
            replacement->data()[index] = entry;
        }
    }
    buckets = replacement;
    used = count;
    collector->release_linked(previous);
}

void ValueMap::set(const Value& key, const Value& value) {
    if (const char* reason = weak_field_error(key, value)) {
        throw std::invalid_argument(reason);
    }
    // A caller may pass references into this table. Rehash releases the old
    // bucket allocation, so keep both inputs independent of its lifetime.
    const Value stable_key = key;
    const Value stable_value = value;
    if (ValueMapEntry* existing = find(stable_key)) {
        existing->second = stable_value;
        return;
    }
    if (capacity() == 0 || used + 1 >= capacity() - capacity() / 4) {
        // The owner, key and value must survive a collection triggered by growth.
        auto owner_root = collector->root(owner);
        auto key_root = collector->root(stable_key);
        auto value_root = collector->root(stable_value);
        // Rebuild at the same capacity when tombstones, rather than live
        // entries, caused the load threshold. Otherwise grow geometrically.
        std::size_t next = 8;
        if (capacity() != 0) {
            next = count + 1 < capacity() / 2 ? capacity() : capacity() * 2;
        }
        if (next < capacity()) {
            throw std::bad_array_new_length();
        }
        rehash(next);
    }
    const std::size_t length = capacity();
    ValueMapEntry* entries = data();
    std::size_t index = ValueHash{}(stable_key) & (length - 1);
    std::size_t first_deleted = length;
    while (entries[index].state != 0) {
        if (entries[index].state == 2 && first_deleted == length) {
            first_deleted = index;
        }
        index = (index + 1) & (length - 1);
    }
    if (first_deleted != length) {
        index = first_deleted;
    } else {
        ++used;
    }
    entries[index] = {stable_key, stable_value, 1};
    ++count;
}

std::size_t ValueMap::erase(const Value& key) noexcept {
    ValueMapEntry* entry = find(key);
    if (entry == nullptr) {
        return 0;
    }
    entry->first = Value::null();
    entry->second = Value::null();
    entry->state = 2;
    --count;
    return 1;
}

const char* ValueMap::weak_field_error(const Value& key, const Value& value) const noexcept {
    if (weak_keys && !key.is_dynamic_object()) {
        return "weak key must be an object";
    }
    if (weak_values && !value.is_dynamic_object()) {
        return "weak value must be an object";
    }
    return nullptr;
}

const char* ValueMap::set_weak_mode(bool keys, bool values) noexcept {
    for (const ValueMapEntry& entry : *this) {
        if (keys && !entry.first.is_dynamic_object()) {
            return "weak key must be an object";
        }
        if (values && !entry.second.is_dynamic_object()) {
            return "weak value must be an object";
        }
    }
    weak_keys = keys;
    weak_values = values;
    if (buckets != nullptr) {
        buckets->weak_keys = keys;
        buckets->weak_values = values;
    }
    return nullptr;
}

void ValueMap::trace(GarbageCollector& destination) const { destination.mark(buckets); }

} // namespace alang
