#include "alang/object.h"

#include "alang/native.h"
#include "alang/slot_buffer_object.h"
#include "alang/vm.h"

#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace alang {
namespace {

struct FieldIterator final : ObjectInstance {
    std::size_t count{0};
    SlotBufferObject<Value>* entries{nullptr};
    std::size_t next{0};

    explicit FieldIterator(ClassObject* type) : ObjectInstance(type) {}

    void trace(GarbageCollector& collector) override {
        ObjectInstance::trace(collector);
        collector.mark(entries);
    }
};

template <bool Items> int field_next(VM& vm) {
    NativeCall call(vm, Items ? "object.items iterator" : "object.keys iterator");
    FieldIterator& state = *static_cast<FieldIterator*>(call.capture(0).as_instance());
    if (state.next == state.count) {
        // The iterator may be called again after exhaustion; keep its end state.
        vm.gc.release_linked(std::exchange(state.entries, nullptr));
        return 0;
    }
    const std::size_t index = state.next++ * 2;
    const Value key = state.entries->data()[index];
    if constexpr (Items) {
        return call.return_values({key, state.entries->data()[index + 1]});
    } else {
        return call.return_value(key);
    }
}

template <bool Items> Value make_field_iterator(VM& vm, const Value& value) {
    if (!value.is_field_object()) {
        throw std::invalid_argument("field iteration requires an object with fields");
    }
    auto object_root = vm.gc.root(value);
    auto* state = vm.allocate<FieldIterator>(vm.object_class);
    auto state_root = vm.gc.root(state);
    const auto& fields = value.as_field_object()->fields;
    if (!fields.empty()) {
        if (fields.size() > std::numeric_limits<std::size_t>::max() / 2) {
            throw std::bad_array_new_length();
        }
        const std::size_t capacity = fields.size() * 2;
        auto* entries = vm.allocate_extra<SlotBufferObject<Value>>(
            SlotBufferObject<Value>::extra_size(capacity), capacity);
        state->entries = entries;
        for (const auto& entry : fields) {
            entries->push_back(entry.first);
            entries->push_back(Items ? entry.second : Value::null());
        }
        state->count = fields.size();
    }
    const Value capture = Value::from_instance(state);
    return vm.make_c_function(field_next<Items>, 0, &capture, 1);
}

int builtin_object_create(VM& vm) {
    NativeCall call(vm, "object.create");
    if (!call.expect_arguments(0)) {
        return 0;
    }
    return call.return_value(Value::from_plain_object(vm.allocate<PlainObject>()));
}

int builtin_object_has(VM& vm) {
    NativeCall call(vm, "object.has");
    if (!call.expect_arguments(2)) {
        return 0;
    }
    FieldObject* object = call.field_object();
    return object == nullptr ? 0 : call.return_value(Value(object->find_field(call.argument(1)) != nullptr));
}

int builtin_object_raw_get(VM& vm) {
    NativeCall call(vm, "object.raw_get");
    if (!call.expect_arguments(2)) {
        return 0;
    }
    FieldObject* object = call.field_object();
    if (object == nullptr) {
        return 0;
    }
    const Value* field = object->find_field(call.argument(1));
    return call.return_value(field == nullptr ? Value::null() : *field);
}

int builtin_object_raw_set(VM& vm) {
    NativeCall call(vm, "object.raw_set");
    if (!call.expect_arguments(3)) {
        return 0;
    }
    FieldObject* object = call.field_object();
    if (object == nullptr) {
        return 0;
    }
    if (object->frozen) {
        return call.error("cannot modify frozen object");
    }
    if (const char* reason = object->weak_field_error(call.argument(1), call.argument(2))) {
        return call.error(reason);
    }
    object->set_field(call.argument(1), call.argument(2));
    return call.return_value(call.argument(0));
}

int builtin_object_erase(VM& vm) {
    NativeCall call(vm, "object.erase");
    if (!call.expect_arguments(2)) {
        return 0;
    }
    FieldObject* object = call.field_object();
    if (object == nullptr) {
        return 0;
    }
    if (object->frozen) {
        return call.error("cannot modify frozen object");
    }
    return call.return_value(Value(object->erase_field(call.argument(1))));
}

int builtin_object_set_weak(VM& vm) {
    NativeCall call(vm, "object.set_weak");
    if (!call.expect_arguments(3) || !call.expect_type(1, ValueType::Bool) ||
        !call.expect_type(2, ValueType::Bool)) {
        return 0;
    }
    FieldObject* object = call.field_object();
    if (object == nullptr) {
        return 0;
    }
    if (object->frozen) {
        return call.error("cannot modify frozen object");
    }
    if (const char* reason = object->set_weak_mode(call.argument(1).as_bool(), call.argument(2).as_bool())) {
        return call.error(reason);
    }
    return call.return_value(call.argument(0));
}

int builtin_object_weak_mode(VM& vm) {
    NativeCall call(vm, "object.weak_mode");
    if (!call.expect_arguments(1)) {
        return 0;
    }
    FieldObject* object = call.field_object();
    return object == nullptr ? 0 : call.return_values({Value(object->has_weak_keys()), Value(object->has_weak_values())});
}

template <bool Items> int builtin_object_iterate(VM& vm) {
    NativeCall call(vm, Items ? "object.items" : "object.keys");
    if (!call.expect_arguments(1) || call.field_object() == nullptr) {
        return 0;
    }
    return call.return_value(make_field_iterator<Items>(vm, call.argument(0)));
}

} // namespace

Value field_keys(VM& vm, const Value& object) { return make_field_iterator<false>(vm, object); }

Value field_items(VM& vm, const Value& object) { return make_field_iterator<true>(vm, object); }

void register_object(VM& vm) {
    ClassObject& type = *vm.object_class;
    set_native_function(vm, type, "create", builtin_object_create, 0);
    set_native_function(vm, type, "has", builtin_object_has, 2);
    set_native_function(vm, type, "raw_get", builtin_object_raw_get, 2);
    set_native_function(vm, type, "raw_set", builtin_object_raw_set, 3);
    set_native_function(vm, type, "erase", builtin_object_erase, 2);
    set_native_function(vm, type, "set_weak", builtin_object_set_weak, 3);
    set_native_function(vm, type, "weak_mode", builtin_object_weak_mode, 1);
    set_native_function(vm, type, "keys", builtin_object_iterate<false>, 1);
    set_native_function(vm, type, "items", builtin_object_iterate<true>, 1);
}

} // namespace alang
