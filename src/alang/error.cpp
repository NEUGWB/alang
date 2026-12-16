#include "alang/error.h"

#include "alang/gc.h"
#include "alang/thread.h"
#include "alang/vm.h"

#include <cstdio>

namespace alang {

void ErrorObject::trace(GarbageCollector& collector) {
    ObjectInstance::trace(collector);
    collector.mark(original_message);
    for (const ErrorFrame& frame : frames) {
        collector.mark(frame.source);
        collector.mark(frame.function);
    }
}

std::string_view ErrorObject::message() const noexcept {
    const Value* field = find_field(ERROR_MESSAGE_FIELD_NAME);
    return field != nullptr && field->is_string() ? field->as_string_view() : original_message.view();
}

std::string ErrorObject::trace_text() const {
    const ErrorFrame* first_source = nullptr;
    for (const ErrorFrame& frame : frames) {
        if (frame.kind != ErrorFrameKind::CFunction) {
            first_source = &frame;
            break;
        }
    }

    std::string result;
    if (first_source != nullptr) {
        result += first_source->source.view();
        result += ':';
        result += std::to_string(first_source->line);
        result += ": ";
    }
    result += message();
    if (first_source == nullptr) {
        return result;
    }

    result += "\nstack traceback:";
    for (const ErrorFrame& frame : frames) {
        result += "\n    ";
        if (frame.kind == ErrorFrameKind::CFunction) {
            char buffer[64];
            std::snprintf(buffer, sizeof(buffer), "[C]: in cfunction@0x%llx",
                static_cast<unsigned long long>(frame.c_function));
            result += buffer;
            continue;
        }

        result += frame.source.view();
        result += ':';
        result += std::to_string(frame.line);
        if (frame.kind == ErrorFrameKind::Chunk) {
            result += ": in chunk";
        } else if (frame.function.empty()) {
            result += ": in anonymous function #";
            result += std::to_string(frame.function_index);
        } else {
            result += ": in function '";
            result += frame.function.view();
            result += '\'';
        }
    }
    return result;
}

namespace {

void error_runtime_error(VM& vm, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": " + std::string(message));
}

int builtin_error_trace(VM& vm) {
    Thread& thread = *vm.current_thread();
    ErrorObject* object = thread.stack.local(0).is_instance()
                              ? dynamic_cast<ErrorObject*>(thread.stack.local(0).as_instance())
                              : nullptr;
    if (object == nullptr) {
        error_runtime_error(vm, "error.trace receiver must be error");
        return 0;
    }
    thread.stack.set_local(0, vm.make_string(object->trace_text()));
    return 1;
}

int builtin_error_raise(VM& vm) {
    Thread& thread = *vm.current_thread();
    if (thread.argument_count() != 1) {
        error_runtime_error(vm, "error.raise expects 1 argument");
        return 0;
    }

    const Value raised = thread.stack.local(0);
    if (raised.is_string()) {
        error_runtime_error(vm, raised.as_string_view());
        return 0;
    }
    if (vm.is_error(raised)) {
        ErrorObject* object = static_cast<ErrorObject*>(raised.as_instance());
        vm.attach_error_trace(*object, thread, thread.ip);
        thread.set_error(object);
        return 0;
    }

    error_runtime_error(vm, "error.raise expects string or error");
    return 0;
}

void add_error_method(VM& vm, ClassObject& class_value, const char* name, CFunction function, std::size_t arity) {
    Value callable = vm.make_c_function(function, arity);
    auto callable_root = vm.gc.root(callable);
    const StringValue member_name = vm.make_string_value(name);
    class_value.add_method(member_name, callable.as_closure());
}

void add_error_class_member(VM& vm, ClassObject& class_value, const char* name, CFunction function,
    std::size_t arity) {
    Value callable = vm.make_c_function(function, arity);
    auto callable_root = vm.gc.root(callable);
    const StringValue member_name = vm.make_string_value(name);
    class_value.set_field(member_name, callable);
}

} // namespace

void register_error(VM& vm) {
    const StringValue class_name = vm.make_string_value(ERROR_GLOBAL_NAME);
    auto class_name_root = vm.gc.root(class_name.as_value());
    vm.error_class = vm.make_class(class_name, false);
    add_error_class_member(vm, *vm.error_class, "raise", builtin_error_raise, 1);
    add_error_method(vm, *vm.error_class, "trace", builtin_error_trace, 1);
    vm.define_global(ERROR_GLOBAL_NAME, Value::from_class(vm.error_class));
}

} // namespace alang
