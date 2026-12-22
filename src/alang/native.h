#pragma once

#include "alang/value.h"

#include <initializer_list>
#include <string_view>
#include <type_traits>

namespace alang {

// Reports a script error on the current thread. Return this from a CFunction.
int native_error(VM& vm, std::string_view message);

// A borrowed view of the active CFunction call, not a VM owner or GC root.
// Argument values are copied so stack growth cannot invalidate a reference.
// name must outlive this view. Read arguments before overwriting their result slots.
class NativeCall {
public:
    explicit NativeCall(VM& vm, std::string_view name);

    std::size_t argument_count() const noexcept;
    // Missing arguments return null, without reading past the actual argument area.
    Value argument(std::size_t index) const;
    Value capture(std::size_t index) const;
    void set_capture(std::size_t index, const Value& value);

    bool expect_arguments(std::size_t count);
    bool expect_arguments(std::size_t minimum, std::size_t maximum);
    // String includes short strings; Function includes CFunction.
    bool expect_type(std::size_t index, ValueType type);
    FieldObject* field_object(std::size_t index = 0);

    template <typename T> T* instance(std::size_t index = 0) {
        static_assert(std::is_base_of<ObjectInstance, T>::value, "T must derive from ObjectInstance");
        const Value value = argument(index);
        T* result = value.is_instance() ? dynamic_cast<T*>(value.as_instance()) : nullptr;
        if (result == nullptr) {
            error("argument has the wrong native instance type");
        }
        return result;
    }

    int error(std::string_view message);
    void set_result(std::size_t index, const Value& value);
    int return_value(const Value& value);
    int return_values(std::initializer_list<Value> values);

private:
    VM& vm;
    Thread& thread;
    std::string_view name;
};

// Arity is the minimum number of initialized parameter slots, not validation.
// Method arity includes the receiver at slot 0. Captures become closed upvalues.
// These helpers root the owner and callable during allocation, and reject frozen owners.
bool set_native_function(VM& vm, FieldObject& owner, std::string_view name, CFunction function, std::size_t arity = 0,
    const Value* captures = nullptr, std::size_t capture_count = 0);
bool set_native_method(VM& vm, ClassObject& owner, std::string_view name, CFunction function, std::size_t arity = 1,
    const Value* captures = nullptr, std::size_t capture_count = 0);

} // namespace alang
