#include "alang/thread.h"

#include "alang/gc.h"
#include "alang/vm.h"

namespace alang {

void Thread::trace(GarbageCollector& collector) {
    ObjectInstance::trace(collector);
    collector.mark(error.get());
    collector.mark(closure);
    for (const Value& value : stack) {
        collector.mark(value);
    }
    for (const FrameInfo& frame : call_stack) {
        collector.mark(frame.closure);
    }
    for (const auto& item : open_upvalues) {
        collector.mark(item.second);
    }
}

void Thread::set_state(ThreadState value) {
    state = value;
    set_field_unchecked(StringValue::from_short(THREAD_STATE_FIELD_NAME), Value(static_cast<std::int64_t>(value)));
}

void Thread::set_error(std::string_view message) { error.set(owner->make_error(*this, message)); }

namespace {

void thread_runtime_error(VM& vm, const std::string& message) {
    Thread& current = *vm.current_thread();
    current.set_error("ip=" + std::to_string(current.ip) + ": " + message);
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

Thread* thread_receiver(VM& vm, std::string_view method) {
    const Value& receiver = vm.current_thread()->stack.local(0);
    if (!receiver.is_instance()) {
        thread_runtime_error(vm, "thread." + std::string(method) + " receiver must be thread");
        return nullptr;
    }
    Thread* thread = dynamic_cast<Thread*>(receiver.as_instance());
    if (thread == nullptr || thread->owner != &vm) {
        thread_runtime_error(vm, "thread." + std::string(method) + " receiver must be thread");
        return nullptr;
    }
    return thread;
}

int builtin_thread_create(VM& vm) {
    Thread& current = *vm.current_thread();
    const Value function = current.stack.local(0);
    if (!function.is_function()) {
        thread_runtime_error(vm, "thread.create argument must be function");
        return 0;
    }

    Thread* thread = vm.create_thread(function);
    if (thread == nullptr) {
        thread_runtime_error(vm, "thread.create failed");
        return 0;
    }
    current.stack.set_local(0, Value::from_instance(thread));
    return 1;
}

int builtin_thread_current(VM& vm) {
    Thread* current = vm.current_thread();
    current->stack.set_local(0, Value::from_instance(current));
    return 1;
}

int builtin_thread_run(VM& vm) {
    Thread& caller = *vm.current_thread();
    Thread* thread = thread_receiver(vm, "run");
    if (thread == nullptr) {
        return 0;
    }
    if (thread->state != ThreadState::Ready && thread->state != ThreadState::Suspended) {
        thread_runtime_error(vm, "thread.run requires a ready or suspended thread");
        return 0;
    }

    const std::size_t argument_count = caller.argument_count();
    if (thread->state == ThreadState::Suspended && argument_count != 1) {
        thread_runtime_error(vm, "resuming a suspended thread does not accept arguments");
        return 0;
    }
    if (thread->state == ThreadState::Ready) {
        try {
            thread->stack.reserve(static_cast<int>(argument_count > 0 ? argument_count - 1 : 0));
            for (std::size_t i = 1; i < argument_count; ++i) {
                thread->stack.push(caller.stack.local(static_cast<int>(i)));
            }
        } catch (...) {
            thread->stack.truncate(0);
            throw;
        }
    }

    const int result_start = caller.stack.size();
    int result_count = 0;
    if (!vm.run(thread, result_count)) {
        return 0;
    }
    vm.move_stack_values(caller, result_start, caller.stack.fp, result_count);
    return result_count;
}

int builtin_thread_error(VM& vm) {
    Thread& caller = *vm.current_thread();
    Thread* thread = thread_receiver(vm, "error");
    if (thread == nullptr) {
        return 0;
    }
    if (caller.argument_count() != 1) {
        thread_runtime_error(vm, "thread.error expects no arguments");
        return 0;
    }
    caller.stack.set_local(0, thread->error.as_value());
    return 1;
}

} // namespace

void register_thread(VM& vm) {
    Value thread_class = Value::from_class(vm.thread_class);
    auto root = vm.gc.root(thread_class);
    ClassObject& class_value = *thread_class.as_class();
    add_native_class_member(vm, class_value, "create", builtin_thread_create, 1, false);
    add_native_class_member(vm, class_value, "current", builtin_thread_current, 0, false);
    add_native_class_member(vm, class_value, "run", builtin_thread_run, 1, true);
    add_native_class_member(vm, class_value, "error", builtin_thread_error, 1, true);
    class_value.set_field(vm.make_string_value("ready"), Value(static_cast<std::int64_t>(ThreadState::Ready)));
    class_value.set_field(vm.make_string_value("running"), Value(static_cast<std::int64_t>(ThreadState::Running)));
    class_value.set_field(vm.make_string_value("suspended"), Value(static_cast<std::int64_t>(ThreadState::Suspended)));
    class_value.set_field(vm.make_string_value("dead"), Value(static_cast<std::int64_t>(ThreadState::Dead)));
    class_value.frozen = true;
    vm.define_global(THREAD_GLOBAL_NAME, thread_class);
}

} // namespace alang
