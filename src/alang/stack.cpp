#include "alang/stack.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>

namespace alang {

namespace {

constexpr int MINIMUM_STACK_CAPACITY = 64;

static_assert(std::is_trivially_copyable<Value>::value, "Stack requires Value to be trivially copyable");
static_assert(std::is_trivially_destructible<Value>::value, "Stack requires Value to be trivially destructible");
static_assert(std::is_nothrow_copy_constructible<Value>::value, "Stack requires no-throw Value copies");
static_assert(std::is_nothrow_copy_assignable<Value>::value, "Stack requires no-throw Value assignment");

} // namespace

Stack::~Stack() { delete[] slots; }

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
    if (required_capacity <= allocated) {
        return;
    }

    int next = allocated == 0 ? MINIMUM_STACK_CAPACITY : allocated;
    while (next < required_capacity) {
        if (next > std::numeric_limits<int>::max() / 2) {
            next = required_capacity;
            break;
        }
        next *= 2;
    }

    // Value's trivial default constructor establishes object lifetimes without
    // initializing payload bytes. Only slots below top are ever observed.
    Value* replacement = new Value[static_cast<std::size_t>(next)];
    if (top != 0) {
        std::copy_n(slots, top, replacement);
    }
    delete[] slots;
    slots = replacement;
    allocated = next;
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
    if (index < 0 || index >= top) {
        throw std::out_of_range("stack index is above top");
    }
    return slots[index];
}

const Value& Stack::at(int index) const {
    if (index < 0 || index >= top) {
        throw std::out_of_range("stack index is above top");
    }
    return slots[index];
}

void Stack::set_local(int index, const Value& value) { set_at(absolute_local_index(index), value); }

void Stack::set_at(int index, const Value& value) {
    if (index < 0) {
        throw std::out_of_range("negative stack index");
    }
    // value may refer to a stack slot invalidated by reserve().
    const Value copy = value;
    ensure(index);
    write_unchecked(index, copy);
}

// top is also the end of the most recent call results, not a fixed register
// window boundary. A later legal instruction can therefore expose a gap; make
// that gap valid null Values before GC is allowed to scan [0, top).
void Stack::write_unchecked(int index, const Value& value) noexcept {
    if (index >= top) {
        if (index > top) {
            const Value null_value = Value::null();
            std::fill(slots + top, slots + index, null_value);
        }
        top = index + 1;
    }
    slots[index] = value;
}

void Stack::write_int_unchecked(int index, std::int64_t value) noexcept {
    if (index >= top) {
        if (index > top) {
            const Value null_value = Value::null();
            std::fill(slots + top, slots + index, null_value);
        }
        top = index + 1;
    }
    std::memcpy(slots[index].payload, &value, sizeof(value));
    slots[index].type = ValueType::Int;
}

void Stack::push(const Value& value) { set_at(top, value); }

void Stack::truncate(int size) {
    if (size < 0 || size > top) {
        throw std::out_of_range("invalid stack top");
    }
    top = size;
    if (fp > top) {
        fp = top;
    }
}

void Stack::erase(int first, int last) {
    if (first < 0 || first > last || last > top) {
        throw std::out_of_range("invalid stack erase range");
    }
    const int removed = last - first;
    if (removed == 0) {
        return;
    }
    std::memmove(slots + first, slots + last, static_cast<std::size_t>(top - last) * sizeof(Value));
    top -= removed;
    if (fp > top) {
        fp = top;
    }
}

void Stack::shrink_if_sparse() noexcept {
    if (allocated <= MINIMUM_STACK_CAPACITY || top > allocated / 4) {
        return;
    }

    const int target = std::max(MINIMUM_STACK_CAPACITY, top > std::numeric_limits<int>::max() / 2 ? top : top * 2);
    Value* replacement = new (std::nothrow) Value[static_cast<std::size_t>(target)];
    if (replacement == nullptr) {
        return;
    }
    if (top != 0) {
        std::copy_n(slots, top, replacement);
    }
    delete[] slots;
    slots = replacement;
    allocated = target;
}

} // namespace alang
