#include "alang/stack.h"

#include <cstring>
#include <limits>

namespace alang {

void Stack::ensure(int index) {
    if (index < 0) {
        throw std::out_of_range("negative stack index");
    }
    if (index == std::numeric_limits<int>::max()) {
        throw std::length_error("stack index is too large");
    }
    reserve(index + 1);
}

void Stack::reserve(int required_capacity) {
    if (required_capacity < 0) {
        throw std::out_of_range("negative stack capacity");
    }
    storage.reserve(required_capacity);
}

int Stack::absolute_local_index(int index) const {
    if (index < 0 || index > std::numeric_limits<int>::max() - fp) {
        throw std::out_of_range("invalid local index");
    }
    return fp + index;
}

Value& Stack::local(int index) { return at(absolute_local_index(index)); }

const Value& Stack::local(int index) const { return at(absolute_local_index(index)); }

Value& Stack::at(int index) {
    if (index < 0 || index >= size()) {
        throw std::out_of_range("stack index is above top");
    }
    return storage.data()[index];
}

const Value& Stack::at(int index) const {
    if (index < 0 || index >= size()) {
        throw std::out_of_range("stack index is above top");
    }
    return storage.data()[index];
}

void Stack::set_local(int index, const Value& value) { set_at(absolute_local_index(index), value); }

void Stack::set_at(int index, const Value& value) {
    if (index < 0) {
        throw std::out_of_range("negative stack index");
    }
    // value may refer to a stack slot invalidated by reserve().
    const Value copy = value;
    ensure(index);
    if (index > size()) {
        initialize_null(size(), index);
    }
    if (index >= size()) {
        storage.set_size_unchecked(index + 1);
    }
    write_unchecked(index, copy);
}

void Stack::initialize_null(int first, int last) noexcept {
    for (int index = first; index < last; ++index) {
        storage.data()[index].type = ValueType::Null;
    }
}

void Stack::write_unchecked(int index, const Value& value) noexcept { storage.data()[index] = value; }

void Stack::write_int_unchecked(int index, std::int64_t value) noexcept {
    std::memcpy(storage.data()[index].payload, &value, sizeof(value));
    storage.data()[index].type = ValueType::Int;
}

void Stack::push(const Value& value) { set_at(size(), value); }

void Stack::truncate(int size) {
    storage.truncate(size);
    if (fp > size) {
        fp = size;
    }
}

void Stack::erase(int first, int last) {
    storage.erase(first, last);
    if (fp > size()) {
        fp = size();
    }
}

void Stack::_set_top(int size) noexcept {
    storage.set_size_unchecked(size);
    if (fp > size) {
        fp = size;
    }
}

} // namespace alang
