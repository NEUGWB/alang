#include "alang/array.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>

namespace alang {

void ArrayObject::push(const Value& value) { elements.push_back(value); }

void ArrayObject::set(std::size_t index, const Value& value) {
    assert(index < elements.size());
    elements[index] = value;
}

void ArrayObject::resize(std::size_t size) { elements.resize(size, Value::null()); }

void ArrayObject::clear() noexcept { elements.clear(); }

void ArrayObject::trace(GarbageCollector& collector) {
    ObjectInstance::trace(collector);
    for (const Value& element : elements) {
        collector.mark(element);
    }
}

namespace {

struct ArraySortError {};

void array_runtime_error(VM& vm, const std::string& message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + message);
}

void add_native_class_member(VM& vm, ClassObject& class_value, const char* name, CFunction function, std::size_t arity,
    bool is_method) {
    Value callable = vm.make_c_function(function, arity);
    auto root = vm.gc.root(callable);
    const StringValue member_name = vm.make_string_value(name);
    if (is_method) {
        class_value.add_method(member_name, callable.as_closure());
    } else {
        class_value.set_field(member_name, callable);
    }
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

bool array_index_result(VM& vm, const char* method_name, std::size_t index, Value& result) {
    if (index > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        array_runtime_error(vm, std::string("array.") + method_name + " index is too large");
        return false;
    }
    result = Value(static_cast<std::int64_t>(index));
    return true;
}

ArrayObject* create_array(VM& vm, Value& result) {
    const Value* array_class = vm.find_global(ARRAY_GLOBAL_NAME);
    if (array_class == nullptr || !array_class->is_class()) {
        array_runtime_error(vm, "array class is not registered");
        return nullptr;
    }
    result = Value::from_instance(vm.allocate<ArrayObject>(array_class->as_class()));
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
            Value result = Value::null();
            if (!array_index_result(vm, "find", index, result)) {
                return 0;
            }
            thread.stack.set_local(0, result);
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
            Value result = Value::null();
            if (!array_index_result(vm, "find_if", index, result)) {
                return 0;
            }
            thread.stack.set_local(0, result);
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
    array->elements.insert(array->elements.begin() + static_cast<std::size_t>(index), value);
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
    array->elements.erase(array->elements.begin() + index);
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
    if (removed_indices.size() > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        array_runtime_error(vm, "array.remove_if result is too large");
        return 0;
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
    array->elements.erase(array->elements.begin() + write_index, array->elements.end());
    thread.stack.set_local(0, Value(static_cast<std::int64_t>(removed_indices.size())));
    return 1;
}

int builtin_array_size(VM& vm) {
    ArrayObject* array = array_receiver(vm, "size");
    if (array == nullptr)
        return 0;
    if (array->elements.size() > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        array_runtime_error(vm, "array.size result is too large");
        return 0;
    }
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

int builtin_array_tostring(VM& vm) {
    ArrayObject* array = array_receiver(vm, "tostring");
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
    ArrayObject* array = array_receiver(vm, "sort");
    if (array == nullptr)
        return 0;

    Value sorted_value = Value::from_instance(vm.allocate<ArrayObject>(array->class_value));
    auto sorted_root = vm.gc.root(sorted_value);
    ArrayObject* sorted = dynamic_cast<ArrayObject*>(sorted_value.as_instance());
    assert(sorted != nullptr);
    sorted->elements = array->elements;
    try {
        std::stable_sort(sorted->elements.begin(), sorted->elements.end(),
            [&vm](const Value& left, const Value& right) {
                Value result = Value::null();
                if (!vm.compare(Op::Lt, left, right, result)) {
                    throw ArraySortError{};
                }
                return result.as_bool();
            });
    } catch (const ArraySortError&) {
        return 0;
    }
    array->elements.swap(sorted->elements);
    return 0;
}

} // namespace

void register_array(VM& vm) {
    const StringValue class_name = vm.make_string_value(ARRAY_GLOBAL_NAME);
    auto name_root = vm.gc.root(class_name.as_value());
    Value array_class = Value::from_class(vm.allocate<ClassObject>(class_name, false));
    auto root = vm.gc.root(array_class);
    ClassObject& class_value = *array_class.as_class();
    add_native_class_member(vm, class_value, "create", builtin_array_create, 0, false);
    add_native_class_member(vm, class_value, "from", builtin_array_from, 1, false);
    add_native_class_member(vm, class_value, "push", builtin_array_push, 2, true);
    add_native_class_member(vm, class_value, "extend", builtin_array_extend, 2, true);
    add_native_class_member(vm, class_value, "pop", builtin_array_pop, 1, true);
    add_native_class_member(vm, class_value, "set", builtin_array_set, 3, true);
    add_native_class_member(vm, class_value, "get", builtin_array_get, 2, true);
    add_native_class_member(vm, class_value, "size", builtin_array_size, 1, true);
    add_native_class_member(vm, class_value, "find", builtin_array_find, 2, true);
    add_native_class_member(vm, class_value, "find_if", builtin_array_find_if, 2, true);
    add_native_class_member(vm, class_value, "insert", builtin_array_insert, 3, true);
    add_native_class_member(vm, class_value, "remove_at", builtin_array_remove_at, 2, true);
    add_native_class_member(vm, class_value, "remove_if", builtin_array_remove_if, 2, true);
    add_native_class_member(vm, class_value, "resize", builtin_array_resize, 2, true);
    add_native_class_member(vm, class_value, "clear", builtin_array_clear, 1, true);
    add_native_class_member(vm, class_value, "tostring", builtin_array_tostring, 1, true);
    add_native_class_member(vm, class_value, "sort", builtin_array_sort, 1, true);
    add_native_class_member(vm, class_value, ITER_METAMETHOD_NAME, builtin_array_iter, 1, false);
    vm.define_global(ARRAY_GLOBAL_NAME, array_class);
}
} // namespace alang
