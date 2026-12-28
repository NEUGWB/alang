#include "stdlib/array.h"

#include "alang/native.h"
#include "alang/vm.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace alang {

Value& ArrayElements::operator[](std::size_t index) noexcept {
    assert(index < size());
    return buffer->data()[index];
}

const Value& ArrayElements::operator[](std::size_t index) const noexcept {
    assert(index < size());
    return buffer->data()[index];
}

Value& ArrayElements::at(std::size_t index) {
    if (index >= size()) {
        throw std::out_of_range("array element index out of range");
    }
    return (*this)[index];
}

const Value& ArrayElements::at(std::size_t index) const {
    if (index >= size()) {
        throw std::out_of_range("array element index out of range");
    }
    return (*this)[index];
}

Value& ArrayElements::back() noexcept {
    assert(!empty());
    return (*this)[size() - 1];
}

const Value& ArrayElements::back() const noexcept {
    assert(!empty());
    return (*this)[size() - 1];
}

void ArrayElements::replace_buffer(std::size_t requested_capacity, std::size_t copy_count) {
    assert(requested_capacity >= copy_count);
    if (requested_capacity == 0) {
        SlotBufferObject<Value>* previous = std::exchange(buffer, nullptr);
        vm.gc.release_linked(previous);
        return;
    }
    auto owner_root = vm.gc.root(owner);
    SlotBufferObject<Value>* replacement = vm.allocate_extra<SlotBufferObject<Value>>(
        SlotBufferObject<Value>::extra_size(requested_capacity), requested_capacity);
    for (std::size_t index = 0; index < copy_count; ++index) {
        ::new (static_cast<void*>(replacement->data() + index)) Value((*this)[index]);
    }
    replacement->size = copy_count;
    SlotBufferObject<Value>* previous = buffer;
    buffer = replacement;
    vm.gc.release_linked(previous);
}

void ArrayElements::reserve(std::size_t required) {
    if (required > capacity()) {
        replace_buffer(required, size());
    }
}

void ArrayElements::push_back(Value value) {
    if (size() == capacity()) {
        auto value_root = vm.gc.root(value);
        constexpr std::size_t max_capacity = std::numeric_limits<std::size_t>::max() / sizeof(Value);
        const std::size_t old_capacity = capacity();
        if (old_capacity == max_capacity) {
            throw std::bad_array_new_length();
        }
        const std::size_t next_capacity =
            old_capacity == 0 ? 4 : (old_capacity > max_capacity / 2 ? max_capacity : old_capacity * 2);
        reserve(next_capacity);
    }
    ::new (static_cast<void*>(buffer->data() + buffer->size)) Value(value);
    ++buffer->size;
}

void ArrayElements::pop_back() noexcept {
    assert(!empty());
    --buffer->size;
    if (buffer->size == 0) {
        clear();
    }
}

void ArrayElements::resize(std::size_t requested, Value fill) {
    if (requested == 0) {
        clear();
        return;
    }
    if (requested < size()) {
        if (requested <= capacity() / 4) {
            replace_buffer(requested * 2, requested);
        } else {
            buffer->size = requested;
        }
        return;
    }
    if (requested > capacity()) {
        auto fill_root = vm.gc.root(fill);
        reserve(requested);
    }
    if (buffer == nullptr) {
        return;
    }
    while (buffer->size < requested) {
        ::new (static_cast<void*>(buffer->data() + buffer->size)) Value(fill);
        ++buffer->size;
    }
    buffer->size = requested;
}

void ArrayElements::clear() noexcept {
    vm.gc.release_linked(std::exchange(buffer, nullptr));
}

void ArrayElements::insert(std::size_t index, Value value) {
    assert(index <= size());
    auto value_root = vm.gc.root(value);
    const std::size_t old_size = size();
    push_back(Value::null());
    if (index < old_size) {
        std::memmove(buffer->data() + index + 1, buffer->data() + index, (old_size - index) * sizeof(Value));
    }
    buffer->data()[index] = value;
}

void ArrayElements::erase(std::size_t first, std::size_t last) noexcept {
    assert(first <= last && last <= size());
    if (first == last) {
        return;
    }
    std::memmove(buffer->data() + first, buffer->data() + last, (size() - last) * sizeof(Value));
    buffer->size -= last - first;
    if (buffer->size == 0) {
        clear();
    }
}

void ArrayElements::assign(const ArrayElements& source) {
    assert(&vm == &source.vm);
    if (this == &source) {
        return;
    }
    if (source.empty()) {
        clear();
        return;
    }
    auto owner_root = vm.gc.root(owner);
    auto source_root = vm.gc.root(source.owner);
    SlotBufferObject<Value>* replacement = vm.allocate_extra<SlotBufferObject<Value>>(
        SlotBufferObject<Value>::extra_size(source.size()), source.size());
    for (std::size_t index = 0; index < source.size(); ++index) {
        ::new (static_cast<void*>(replacement->data() + index)) Value(source[index]);
    }
    replacement->size = source.size();
    SlotBufferObject<Value>* previous = buffer;
    buffer = replacement;
    vm.gc.release_linked(previous);
}

void ArrayElements::swap(ArrayElements& other) noexcept {
    assert(&vm == &other.vm);
    std::swap(buffer, other.buffer);
}

void ArrayObject::push(const Value& value) { elements.push_back(value); }

void ArrayObject::set(std::size_t index, const Value& value) { elements.at(index) = value; }

void ArrayObject::resize(std::size_t size) { elements.resize(size, Value::null()); }

void ArrayObject::clear() noexcept { elements.clear(); }

void ArrayObject::trace(GarbageCollector& collector) {
    ObjectInstance::trace(collector);
    collector.mark(elements.storage());
}

ArrayObject* as_array(const Value& value) noexcept {
    return value.is_instance() ? dynamic_cast<ArrayObject*>(value.as_instance()) : nullptr;
}

Value make_array(VM& vm) {
    const Value* type = vm.find_global(ARRAY_GLOBAL_NAME);
    if (type == nullptr || !type->is_class()) {
        throw std::logic_error("array class is not registered");
    }
    return Value::from_instance(vm.allocate<ArrayObject>(vm, type->as_class()));
}

namespace {

struct ArraySortError {};

struct ActiveArrayComparison {
    const ArrayObject* left;
    const ArrayObject* right;
    bool equality;
};

thread_local std::vector<ActiveArrayComparison> active_array_comparisons;

bool is_active_array_comparison(const ArrayObject& left, const ArrayObject& right, bool equality) {
    return std::find_if(active_array_comparisons.begin(), active_array_comparisons.end(),
               [&left, &right, equality](const ActiveArrayComparison& comparison) {
                   if (comparison.equality != equality) {
                       return false;
                   }
                   return equality ? ((comparison.left == &left && comparison.right == &right) ||
                                         (comparison.left == &right && comparison.right == &left))
                                   : (comparison.left == &left && comparison.right == &right);
               }) != active_array_comparisons.end();
}

class ArrayComparisonGuard {
public:
    ArrayComparisonGuard(const ArrayObject& left, const ArrayObject& right, bool equality) {
        active_array_comparisons.push_back({&left, &right, equality});
    }

    ~ArrayComparisonGuard() { active_array_comparisons.pop_back(); }

    ArrayComparisonGuard(const ArrayComparisonGuard&) = delete;
    ArrayComparisonGuard& operator=(const ArrayComparisonGuard&) = delete;
};

void array_runtime_error(VM& vm, const std::string& message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + message);
}

ArrayObject* array_receiver(VM& vm, const char* method_name) {
    const Value& receiver = vm.current_thread()->stack.local(0);
    if (!receiver.is_instance()) {
        array_runtime_error(vm, std::string("array.") + method_name + " receiver must be array");
        return nullptr;
    }
    ArrayObject* array = dynamic_cast<ArrayObject*>(receiver.as_instance());
    if (array == nullptr) {
        array_runtime_error(vm, std::string("array.") + method_name + " receiver must be array");
    }
    return array;
}

bool array_index(VM& vm, const char* method_name, const Value& value, std::size_t size, std::size_t& result) {
    if (!value.is_int()) {
        array_runtime_error(vm, std::string("array.") + method_name + " index must be int");
        return false;
    }
    const std::int64_t index = value.as_int();
    if (index < 0 || static_cast<std::uint64_t>(index) >= size) {
        array_runtime_error(vm, std::string("array.") + method_name + " index out of range");
        return false;
    }
    result = static_cast<std::size_t>(index);
    return true;
}

bool array_size_argument(VM& vm, const Value& value, std::size_t& result) {
    if (!value.is_int()) {
        array_runtime_error(vm, "array.resize size must be int");
        return false;
    }
    const std::int64_t size = value.as_int();
    if (size < 0 ||
        static_cast<std::uint64_t>(size) > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        array_runtime_error(vm, "array.resize size must be non-negative");
        return false;
    }
    result = static_cast<std::size_t>(size);
    return true;
}

template <typename Callback> bool visit_iterable(VM& vm, const Value& source, Callback&& callback) {
    Thread& thread = *vm.current_thread();
    Value iterator = Value::null();
    Value callable = Value::null();
    if (!vm.prepare_iterator(source, iterator, callable)) {
        return false;
    }
    auto iterator_root = vm.gc.root(iterator);
    auto callable_root = vm.gc.root(callable);

    const int saved_top = thread.stack.size();
    while (true) {
        const int function_slot = thread.stack.size();
        thread.stack.push(callable);
        int argument_count = 0;
        if (!iterator.is_function()) {
            thread.stack.push(iterator);
            argument_count = 1;
        }

        int result_count = 0;
        if (!vm.call_from_c_function(function_slot, argument_count, result_count)) {
            thread.stack.truncate(saved_top);
            return false;
        }
        if (result_count == 0) {
            thread.stack.truncate(saved_top);
            return true;
        }

        const Value value = thread.stack.at(function_slot);
        callback(value);
        thread.stack.truncate(saved_top);
    }
}

bool call_predicate(VM& vm, const Value& predicate, const Value& value, bool& result) {
    Thread& thread = *vm.current_thread();
    const int saved_top = thread.stack.size();
    const int function_slot = saved_top;
    thread.stack.push(predicate);
    thread.stack.push(value);

    int result_count = 0;
    if (!vm.call_from_c_function(function_slot, 1, result_count)) {
        thread.stack.truncate(saved_top);
        return false;
    }

    const Value predicate_result = result_count == 0 ? Value::null() : thread.stack.at(function_slot);
    const char* conversion_error = nullptr;
    const Value boolean = bool_eval(predicate_result, conversion_error);
    thread.stack.truncate(saved_top);
    if (conversion_error != nullptr) {
        array_runtime_error(vm, std::string("array predicate ") + conversion_error);
        return false;
    }
    result = boolean.as_bool();
    return true;
}

bool call_sort_comparator(VM& vm, const Value& comparator, const Value& left, const Value& right, bool& result) {
    Thread& thread = *vm.current_thread();
    const int saved_top = thread.stack.size();
    const int function_slot = saved_top;
    thread.stack.push(comparator);
    thread.stack.push(left);
    thread.stack.push(right);

    int result_count = 0;
    if (!vm.call_from_c_function(function_slot, 2, result_count)) {
        thread.stack.truncate(saved_top);
        return false;
    }

    const Value comparator_result = result_count == 0 ? Value::null() : thread.stack.at(function_slot);
    const char* conversion_error = nullptr;
    const Value boolean = bool_eval(comparator_result, conversion_error);
    thread.stack.truncate(saved_top);
    if (conversion_error != nullptr) {
        array_runtime_error(vm, std::string("array.sort comparator result ") + conversion_error);
        return false;
    }
    result = boolean.as_bool();
    return true;
}

bool call_sort_key(VM& vm, const Value& key_function, const Value& value, Value& result) {
    Thread& thread = *vm.current_thread();
    const int saved_top = thread.stack.size();
    const int function_slot = saved_top;
    thread.stack.push(key_function);
    thread.stack.push(value);

    int result_count = 0;
    if (!vm.call_from_c_function(function_slot, 1, result_count)) {
        thread.stack.truncate(saved_top);
        return false;
    }
    result = result_count == 0 ? Value::null() : thread.stack.at(function_slot);
    thread.stack.truncate(saved_top);
    return true;
}

ArrayObject* array_operand(VM& vm, const Value& value, const char* operation) {
    if (value.is_instance()) {
        if (ArrayObject* array = dynamic_cast<ArrayObject*>(value.as_instance())) {
            return array;
        }
    }
    array_runtime_error(vm, std::string("array ") + operation + " expects two arrays");
    return nullptr;
}

bool comparison_sizes_unchanged(VM& vm, const ArrayObject& left, const ArrayObject& right, std::size_t left_size,
    std::size_t right_size) {
    if (left.elements.size() == left_size && right.elements.size() == right_size) {
        return true;
    }
    array_runtime_error(vm, "array comparison must not change array size");
    return false;
}

int builtin_array_equal(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* left =
        thread.stack.local(0).is_instance() ? dynamic_cast<ArrayObject*>(thread.stack.local(0).as_instance()) : nullptr;
    ArrayObject* right =
        thread.stack.local(1).is_instance() ? dynamic_cast<ArrayObject*>(thread.stack.local(1).as_instance()) : nullptr;
    if (left == nullptr || right == nullptr) {
        thread.stack.set_local(0, Value(false));
        return 1;
    }
    if (left == right) {
        thread.stack.set_local(0, Value(true));
        return 1;
    }
    if (is_active_array_comparison(*left, *right, true)) {
        thread.stack.set_local(0, Value(true));
        return 1;
    }
    if (left->elements.size() != right->elements.size()) {
        thread.stack.set_local(0, Value(false));
        return 1;
    }

    ArrayComparisonGuard comparison_guard(*left, *right, true);
    const std::size_t left_size = left->elements.size();
    const std::size_t right_size = right->elements.size();
    for (std::size_t index = 0; index < left_size; ++index) {
        const Value left_element = left->elements[index];
        const Value right_element = right->elements[index];
        auto left_root = vm.gc.root(left_element);
        auto right_root = vm.gc.root(right_element);
        Value equal = Value::null();
        if (!vm.compare(Op::Eq, left_element, right_element, equal)) {
            return 0;
        }
        if (!comparison_sizes_unchanged(vm, *left, *right, left_size, right_size)) {
            return 0;
        }
        if (!equal.as_bool()) {
            thread.stack.set_local(0, Value(false));
            return 1;
        }
    }
    thread.stack.set_local(0, Value(true));
    return 1;
}

bool array_lexicographical_less(VM& vm, ArrayObject& left, ArrayObject& right, bool& result) {
    if (&left == &right) {
        result = false;
        return true;
    }
    if (is_active_array_comparison(left, right, false)) {
        result = false;
        return true;
    }
    ArrayComparisonGuard comparison_guard(left, right, false);
    const std::size_t left_size = left.elements.size();
    const std::size_t right_size = right.elements.size();
    const std::size_t shared_size = std::min(left_size, right_size);
    for (std::size_t index = 0; index < shared_size; ++index) {
        const Value left_element = left.elements[index];
        const Value right_element = right.elements[index];
        auto left_root = vm.gc.root(left_element);
        auto right_root = vm.gc.root(right_element);
        Value less = Value::null();
        if (!vm.compare(Op::Lt, left_element, right_element, less)) {
            return false;
        }
        if (!comparison_sizes_unchanged(vm, left, right, left_size, right_size)) {
            return false;
        }
        if (less.as_bool()) {
            result = true;
            return true;
        }
        if (!vm.compare(Op::Lt, right_element, left_element, less)) {
            return false;
        }
        if (!comparison_sizes_unchanged(vm, left, right, left_size, right_size)) {
            return false;
        }
        if (less.as_bool()) {
            result = false;
            return true;
        }
    }
    result = left_size < right_size;
    return true;
}

int builtin_array_less(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* left = array_operand(vm, thread.stack.local(0), "comparison");
    ArrayObject* right = array_operand(vm, thread.stack.local(1), "comparison");
    if (left == nullptr || right == nullptr) {
        return 0;
    }
    bool result = false;
    if (!array_lexicographical_less(vm, *left, *right, result)) {
        return 0;
    }
    thread.stack.set_local(0, Value(result));
    return 1;
}

int builtin_array_less_equal(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* left = array_operand(vm, thread.stack.local(0), "comparison");
    ArrayObject* right = array_operand(vm, thread.stack.local(1), "comparison");
    if (left == nullptr || right == nullptr) {
        return 0;
    }
    bool right_less = false;
    if (!array_lexicographical_less(vm, *right, *left, right_less)) {
        return 0;
    }
    thread.stack.set_local(0, Value(!right_less));
    return 1;
}

ArrayObject* create_array(VM& vm, Value& result) {
    const Value* array_class = vm.find_global(ARRAY_GLOBAL_NAME);
    if (array_class == nullptr || !array_class->is_class()) {
        array_runtime_error(vm, "array class is not registered");
        return nullptr;
    }
    result = make_array(vm);
    return static_cast<ArrayObject*>(result.as_instance());
}

int builtin_array_create(VM& vm) {
    Value result = Value::null();
    ArrayObject* array = create_array(vm, result);
    if (array == nullptr) {
        return 0;
    }
    auto root = vm.gc.root(result);
    Thread& thread = *vm.current_thread();
    for (std::size_t i = 0; i < thread.argument_count(); ++i) {
        array->push(thread.stack.local(static_cast<int>(i)));
    }
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_array_from(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        array_runtime_error(vm, "array.from expects 1 iterable argument");
        return 0;
    }

    Value result = Value::null();
    ArrayObject* array = create_array(vm, result);
    if (array == nullptr) {
        return 0;
    }
    auto result_root = vm.gc.root(result);
    const Value source = thread.stack.local(0);
    if (source.is_plain_object()) {
        const PlainObject* object = source.as_plain_object();
        if (object->find_metamethod(MetaMethod::Iter) == nullptr &&
            object->find_metamethod(MetaMethod::Call) == nullptr) {
            for (std::int64_t index = 0;; ++index) {
                const Value* field = object->find_field(Value(index));
                if (field == nullptr) {
                    break;
                }
                array->push(*field);
            }
            thread.stack.set_local(0, result);
            return 1;
        }
    }
    if (!visit_iterable(vm, source, [array](const Value& value) { array->push(value); })) {
        return 0;
    }
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_array_push(VM& vm) {
    ArrayObject* array = array_receiver(vm, "push");
    if (array == nullptr)
        return 0;
    if (vm.current_thread()->argument_count() != 2) {
        array_runtime_error(vm, "array.push expects 1 value");
        return 0;
    }
    array->push(vm.current_thread()->stack.local(1));
    return 0;
}

int builtin_array_extend(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "extend");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() != 2) {
        array_runtime_error(vm, "array.extend expects 1 iterable argument");
        return 0;
    }

    const Value source = thread.stack.local(1);
    if (source.is_instance() && source.as_instance() == array) {
        const std::size_t original_size = array->elements.size();
        for (std::size_t index = 0; index < original_size; ++index) {
            const Value value = array->elements[index];
            array->push(value);
        }
        return 0;
    }

    if (!visit_iterable(vm, source, [array](const Value& value) { array->push(value); })) {
        return 0;
    }
    return 0;
}

int builtin_array_pop(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "pop");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() != 1) {
        array_runtime_error(vm, "array.pop expects no arguments");
        return 0;
    }
    if (array->elements.empty()) {
        array_runtime_error(vm, "array.pop cannot pop an empty array");
        return 0;
    }

    const Value result = array->elements.back();
    array->elements.pop_back();
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_array_set(VM& vm) {
    ArrayObject* array = array_receiver(vm, "set");
    if (array == nullptr)
        return 0;
    std::size_t index = 0;
    if (!array_index(vm, "set", vm.current_thread()->stack.local(1), array->elements.size(), index)) {
        return 0;
    }
    array->set(index, vm.current_thread()->stack.local(2));
    return 0;
}

int builtin_array_get(VM& vm) {
    ArrayObject* array = array_receiver(vm, "get");
    if (array == nullptr)
        return 0;
    std::size_t index = 0;
    if (!array_index(vm, "get", vm.current_thread()->stack.local(1), array->elements.size(), index)) {
        return 0;
    }
    vm.current_thread()->stack.set_local(0, array->elements[index]);
    return 1;
}

int builtin_array_get_index(VM& vm) {
    NativeCall call(vm, "array.__get");
    if (!call.expect_arguments(2)) {
        return 0;
    }
    ArrayObject* array = call.instance<ArrayObject>();
    if (array == nullptr) {
        return 0;
    }
    const Value key = call.argument(1);
    if (!key.is_int()) {
        // Existing fields and methods have already been checked by the VM.
        return call.error("has no field for key " + print_text(key));
    }
    std::size_t index = 0;
    if (!array_index(vm, "__get", key, array->elements.size(), index)) {
        return 0;
    }
    return call.return_value(array->at(index));
}

int builtin_array_set_index(VM& vm) {
    NativeCall call(vm, "array.__set");
    if (!call.expect_arguments(3)) {
        return 0;
    }
    ArrayObject* array = call.instance<ArrayObject>();
    if (array == nullptr) {
        return 0;
    }
    if (array->frozen) {
        return call.error("cannot modify frozen object");
    }
    const Value key = call.argument(1);
    if (!key.is_int()) {
        // Non-integer keys retain ordinary dynamic-field semantics.
        array->set_field(key, call.argument(2));
        return 0;
    }
    std::size_t index = 0;
    if (!array_index(vm, "__set", key, array->elements.size(), index)) {
        return 0;
    }
    array->set(index, call.argument(2));
    return 0;
}

int builtin_array_find(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "find");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() != 2) {
        array_runtime_error(vm, "array.find expects 1 value");
        return 0;
    }

    const Value target = thread.stack.local(1);
    const std::size_t original_size = array->elements.size();
    for (std::size_t index = 0; index < original_size; ++index) {
        const Value element = array->elements[index];
        Value equal = Value::null();
        if (!vm.compare(Op::Eq, element, target, equal)) {
            return 0;
        }
        if (array->elements.size() != original_size) {
            array_runtime_error(vm, "array.find comparison must not change the array size");
            return 0;
        }
        if (equal.as_bool()) {
            thread.stack.set_local(0, Value(static_cast<std::int64_t>(index)));
            return 1;
        }
    }
    thread.stack.set_local(0, Value::null());
    return 1;
}

int builtin_array_find_if(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "find_if");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() != 2) {
        array_runtime_error(vm, "array.find_if expects 1 predicate");
        return 0;
    }

    const Value predicate = thread.stack.local(1);
    const std::size_t original_size = array->elements.size();
    for (std::size_t index = 0; index < original_size; ++index) {
        const Value element = array->elements[index];
        bool matches = false;
        if (!call_predicate(vm, predicate, element, matches)) {
            return 0;
        }
        if (array->elements.size() != original_size) {
            array_runtime_error(vm, "array.find_if predicate must not change the array size");
            return 0;
        }
        if (matches) {
            thread.stack.set_local(0, Value(static_cast<std::int64_t>(index)));
            return 1;
        }
    }
    thread.stack.set_local(0, Value::null());
    return 1;
}

int builtin_array_insert(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "insert");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() != 3) {
        array_runtime_error(vm, "array.insert expects an index and a value");
        return 0;
    }

    const Value& index_value = thread.stack.local(1);
    if (!index_value.is_int()) {
        array_runtime_error(vm, "array.insert index must be int");
        return 0;
    }
    const std::int64_t index = index_value.as_int();
    if (index < 0 || static_cast<std::uint64_t>(index) > array->elements.size()) {
        array_runtime_error(vm, "array.insert index out of range");
        return 0;
    }
    const Value value = thread.stack.local(2);
    array->elements.insert(static_cast<std::size_t>(index), value);
    return 0;
}

int builtin_array_remove_at(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "remove_at");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() != 2) {
        array_runtime_error(vm, "array.remove_at expects 1 index");
        return 0;
    }

    std::size_t index = 0;
    if (!array_index(vm, "remove_at", thread.stack.local(1), array->elements.size(), index)) {
        return 0;
    }
    const Value result = array->elements[index];
    array->elements.erase(index, index + 1);
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_array_remove_if(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "remove_if");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() != 2) {
        array_runtime_error(vm, "array.remove_if expects 1 predicate");
        return 0;
    }

    const std::size_t original_size = array->elements.size();
    const Value predicate = thread.stack.local(1);
    std::vector<std::size_t> removed_indices;
    for (std::size_t index = 0; index < original_size; ++index) {
        const Value element = array->elements[index];
        bool matches = false;
        if (!call_predicate(vm, predicate, element, matches)) {
            return 0;
        }
        if (array->elements.size() != original_size) {
            array_runtime_error(vm, "array.remove_if predicate must not change the array size");
            return 0;
        }
        if (matches) {
            removed_indices.push_back(index);
        }
    }
    std::size_t removed_cursor = 0;
    std::size_t write_index = 0;
    for (std::size_t read_index = 0; read_index < array->elements.size(); ++read_index) {
        if (removed_cursor < removed_indices.size() && removed_indices[removed_cursor] == read_index) {
            ++removed_cursor;
            continue;
        }
        if (write_index != read_index) {
            array->elements[write_index] = array->elements[read_index];
        }
        ++write_index;
    }
    array->elements.erase(write_index, array->elements.size());
    thread.stack.set_local(0, Value(static_cast<std::int64_t>(removed_indices.size())));
    return 1;
}

int builtin_array_size(VM& vm) {
    ArrayObject* array = array_receiver(vm, "size");
    if (array == nullptr)
        return 0;
    vm.current_thread()->stack.set_local(0, Value(static_cast<std::int64_t>(array->elements.size())));
    return 1;
}

int builtin_array_resize(VM& vm) {
    ArrayObject* array = array_receiver(vm, "resize");
    if (array == nullptr)
        return 0;
    std::size_t size = 0;
    if (!array_size_argument(vm, vm.current_thread()->stack.local(1), size))
        return 0;
    array->resize(size);
    return 0;
}

int builtin_array_clear(VM& vm) {
    ArrayObject* array = array_receiver(vm, "clear");
    if (array == nullptr)
        return 0;
    array->clear();
    return 0;
}

int builtin_array_to_string(VM& vm) {
    ArrayObject* array = array_receiver(vm, "to_string");
    if (array == nullptr) {
        return 0;
    }

    std::string result = "[";
    for (std::size_t index = 0; index < array->elements.size(); ++index) {
        if (index != 0) {
            result += ", ";
        }
        result += print_text(array->elements[index]);
    }
    result += "]";

    vm.current_thread()->stack.set_local(0, vm.make_string(result));
    return 1;
}

int builtin_array_iterator_next(VM& vm) {
    Thread& thread = *vm.current_thread();
    ClosureObject* closure = thread.current_closure();
    if (closure == nullptr || !closure->is_c_function() || closure->upvalue_count != 2) {
        array_runtime_error(vm, "array iterator state is invalid");
        return 0;
    }

    const Value& array_value = vm.read_upvalue(*closure->upvalues[0]);
    const Value& index_value = vm.read_upvalue(*closure->upvalues[1]);
    if (!array_value.is_instance() || !index_value.is_int() || index_value.as_int() < 0) {
        array_runtime_error(vm, "array iterator state is invalid");
        return 0;
    }

    ArrayObject* array = dynamic_cast<ArrayObject*>(array_value.as_instance());
    if (array == nullptr) {
        array_runtime_error(vm, "array iterator state is invalid");
        return 0;
    }

    const std::uint64_t index = static_cast<std::uint64_t>(index_value.as_int());
    if (index >= array->elements.size()) {
        return 0;
    }

    const Value result = array->elements[static_cast<std::size_t>(index)];
    vm.write_upvalue(*closure->upvalues[1], Value(static_cast<std::int64_t>(index + 1)));
    thread.stack.set_local(0, result);
    return 1;
}

int builtin_array_iter(VM& vm) {
    ArrayObject* array = array_receiver(vm, ITER_METAMETHOD_NAME);
    if (array == nullptr) {
        return 0;
    }

    const Value captures[] = {
        Value::from_instance(array),
        Value(static_cast<std::int64_t>(0)),
    };
    const Value iterator = vm.make_c_function(builtin_array_iterator_next, 0, captures, 2);
    vm.current_thread()->stack.set_local(0, iterator);
    return 1;
}

int builtin_array_sort(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "sort");
    if (array == nullptr)
        return 0;
    if (thread.argument_count() < 1 || thread.argument_count() > 2) {
        array_runtime_error(vm, "array.sort expects no arguments or 1 comparator");
        return 0;
    }
    const bool has_comparator = thread.argument_count() == 2;
    const Value comparator = has_comparator ? thread.stack.local(1) : Value::null();
    if (has_comparator && !comparator.is_function()) {
        array_runtime_error(vm, "array.sort comparator must be function");
        return 0;
    }

    Value sorted_value = Value::from_instance(vm.allocate<ArrayObject>(vm, array->class_value));
    auto sorted_root = vm.gc.root(sorted_value);
    ArrayObject* sorted = dynamic_cast<ArrayObject*>(sorted_value.as_instance());
    assert(sorted != nullptr);
    sorted->elements.assign(array->elements);
    try {
        if (sorted->elements.size() > 1) {
            std::stable_sort(sorted->elements.begin(), sorted->elements.end(),
                [&vm, has_comparator, comparator](const Value& left, const Value& right) {
                    bool result = false;
                    if (has_comparator) {
                        if (!call_sort_comparator(vm, comparator, left, right, result)) {
                            throw ArraySortError{};
                        }
                        return result;
                    }
                    Value comparison = Value::null();
                    if (!vm.compare(Op::Lt, left, right, comparison)) {
                        throw ArraySortError{};
                    }
                    return comparison.as_bool();
                });
        }
    } catch (const ArraySortError&) {
        sorted->elements.clear();
        return 0;
    }
    array->elements.swap(sorted->elements);
    sorted->elements.clear();
    return 0;
}

int builtin_array_sort_by(VM& vm) {
    Thread& thread = *vm.current_thread();
    ArrayObject* array = array_receiver(vm, "sort_by");
    if (array == nullptr) {
        return 0;
    }
    if (thread.argument_count() != 2) {
        array_runtime_error(vm, "array.sort_by expects 1 key function");
        return 0;
    }
    const Value key_function = thread.stack.local(1);
    if (!key_function.is_function()) {
        array_runtime_error(vm, "array.sort_by key must be function");
        return 0;
    }

    Value values_value = Value::from_instance(vm.allocate<ArrayObject>(vm, array->class_value));
    auto values_root = vm.gc.root(values_value);
    ArrayObject* values = static_cast<ArrayObject*>(values_value.as_instance());
    values->elements.assign(array->elements);

    Value keys_value = Value::from_instance(vm.allocate<ArrayObject>(vm, array->class_value));
    auto keys_root = vm.gc.root(keys_value);
    ArrayObject* keys = static_cast<ArrayObject*>(keys_value.as_instance());
    keys->elements.reserve(values->elements.size());
    const std::size_t original_size = array->elements.size();
    for (const Value& value : values->elements) {
        Value key = Value::null();
        if (!call_sort_key(vm, key_function, value, key)) {
            return 0;
        }
        if (array->elements.size() != original_size) {
            array_runtime_error(vm, "array.sort_by key function must not change the array size");
            return 0;
        }
        keys->elements.push_back(key);
    }

    std::vector<std::size_t> order(values->elements.size());
    std::iota(order.begin(), order.end(), 0);
    try {
        std::stable_sort(order.begin(), order.end(), [&vm, keys](std::size_t left, std::size_t right) {
            Value result = Value::null();
            if (!vm.compare(Op::Lt, keys->elements[left], keys->elements[right], result)) {
                throw ArraySortError{};
            }
            return result.as_bool();
        });
    } catch (const ArraySortError&) {
        return 0;
    }

    Value sorted_value = Value::from_instance(vm.allocate<ArrayObject>(vm, array->class_value));
    auto sorted_root = vm.gc.root(sorted_value);
    ArrayObject* sorted = static_cast<ArrayObject*>(sorted_value.as_instance());
    sorted->elements.reserve(values->elements.size());
    for (const std::size_t index : order) {
        sorted->elements.push_back(values->elements[index]);
    }
    array->elements.swap(sorted->elements);
    sorted->elements.clear();
    values->elements.clear();
    keys->elements.clear();
    return 0;
}

} // namespace

void register_array(VM& vm) {
    const StringValue class_name = vm.make_string_value(ARRAY_GLOBAL_NAME);
    auto name_root = vm.gc.root(class_name.as_value());
    Value array_class = Value::from_class(vm.make_class(class_name, false));
    auto root = vm.gc.root(array_class);
    ClassObject& class_value = *array_class.as_class();
    set_native_function(vm, class_value, GET_METAMETHOD_NAME, builtin_array_get_index, 2);
    set_native_function(vm, class_value, SET_METAMETHOD_NAME, builtin_array_set_index, 3);
    set_native_function(vm, class_value, "create", builtin_array_create, 0);
    set_native_function(vm, class_value, "from", builtin_array_from, 1);
    set_native_method(vm, class_value, "push", builtin_array_push, 2);
    set_native_method(vm, class_value, "extend", builtin_array_extend, 2);
    set_native_method(vm, class_value, "pop", builtin_array_pop, 1);
    set_native_method(vm, class_value, "set", builtin_array_set, 3);
    set_native_method(vm, class_value, "get", builtin_array_get, 2);
    set_native_method(vm, class_value, "size", builtin_array_size, 1);
    set_native_method(vm, class_value, "find", builtin_array_find, 2);
    set_native_method(vm, class_value, "find_if", builtin_array_find_if, 2);
    set_native_method(vm, class_value, "insert", builtin_array_insert, 3);
    set_native_method(vm, class_value, "remove_at", builtin_array_remove_at, 2);
    set_native_method(vm, class_value, "remove_if", builtin_array_remove_if, 2);
    set_native_method(vm, class_value, "resize", builtin_array_resize, 2);
    set_native_method(vm, class_value, "clear", builtin_array_clear, 1);
    set_native_method(vm, class_value, "to_string", builtin_array_to_string, 1);
    set_native_method(vm, class_value, "sort", builtin_array_sort, 2);
    set_native_method(vm, class_value, "sort_by", builtin_array_sort_by, 2);
    set_native_function(vm, class_value, ITER_METAMETHOD_NAME, builtin_array_iter, 1);
    set_native_function(vm, class_value, EQUAL_METAMETHOD_NAME, builtin_array_equal, 2);
    set_native_function(vm, class_value, LESS_METAMETHOD_NAME, builtin_array_less, 2);
    set_native_function(vm, class_value, LESS_EQUAL_METAMETHOD_NAME, builtin_array_less_equal, 2);
    class_value.frozen = true;
    vm.define_global(ARRAY_GLOBAL_NAME, array_class);
}
} // namespace alang
