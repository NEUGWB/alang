#pragma once

#include "alang/compiled_unit.h"
#include "alang/gc.h"
#include "alang/stack.h"
#include "alang/thread.h"
#include "alang/value.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <type_traits>

namespace alang {

template <typename T> struct SlotBufferObject;

inline constexpr char VERSION_GLOBAL_NAME[] = "__version__";
inline constexpr char PRINT_GLOBAL_NAME[] = "print";
inline constexpr char CALL_GLOBAL_NAME[] = "call";
inline constexpr char GC_GLOBAL_NAME[] = "gc";

int builtin_print(VM& vm);

std::string version_string();

// ============================================================================
// 调试：打印一个 Value
// ============================================================================
std::string value_text(const Value& v);

std::string print_text(const Value& value);

Value bool_eval(const Value& value, const char*& out_error);

enum class ComparisonOrder : std::int8_t {
    Less = -1,
    Equal = 0,
    Greater = 1,
    Unordered = 2,
};

// ============================================================================
// 虚拟机持有 GC、globals 和共享字节码元数据；栈、帧、ip 与错误属于 Thread。
// ============================================================================
struct VM {
    friend class GarbageCollector;
    friend class CallResult;
    friend class Compiler;

    static constexpr std::size_t DEFAULT_CALL_DEPTH_LIMIT = 1024;

    // Declared before every root container so it is destroyed last.
    GarbageCollector gc;
    ValueFields globals;
    ClassObject* null_class{nullptr};
    ClassObject* bool_class{nullptr};
    ClassObject* int_class{nullptr};
    ClassObject* float_class{nullptr};
    ClassObject* function_class{nullptr};
    ClassObject* c_function_class{nullptr};
    ClassObject* string_class{nullptr};
    ClassObject* class_class{nullptr};
    ClassObject* object_class{nullptr};
    ClassObject* array_class{nullptr};
    ClassObject* thread_class{nullptr};
    ClassObject* error_class{nullptr};
    Thread* main_thread{nullptr};

private:
    const CompiledUnitBuilder* compiling_unit{nullptr};
    Thread* active_thread{nullptr};
    SlotBuffer<Value, 8> retained_host_values;
    // Successful imports retain all results; null means zero results.
    ValueMap imported_modules;
    SlotBuffer<StringValue, 4> import_directories;
    std::string standard_module_directory;
    std::size_t next_string_source{1};
    std::size_t call_depth_limit_value{DEFAULT_CALL_DEPTH_LIMIT};
    std::FILE* input_file{stdin};
    std::FILE* output_file{stdout};
    std::FILE* error_file{stderr};

    bool invoke_metamethod(const Value& callable, MetaMethod metamethod, std::string_view operation_kind,
        const Value* arguments, int argument_count, Value& result);

    bool invoke_binary_metamethod(MetaMethod metamethod, std::string_view operation_kind, const Value& lhs,
        const Value& rhs, Value& result, bool& found);

    bool invoke_unary_metamethod(MetaMethod metamethod, std::string_view operation_kind, const Value& operand,
        Value& result, bool& found);

    bool get_member_hashed(const Value& receiver, const Value& key, std::size_t hash, Value& result);

    bool resolve_member_call_hashed(const Value& receiver, const StringValue& name, std::size_t hash, Value& callable,
        bool& pass_receiver);

    template <Op operation, auto IntegerOperation, auto FloatingOperation>
    bool arithmetic_impl(const Value& lhs, const Value& rhs, Value& result);

    template <Op operation, auto IntegerOperation, auto FloatingOperation>
    bool execute_arithmetic_instruction(Stack& stack, int& ip, Instruction instruction);

    template <Op operation> bool bitwise_impl(const Value& lhs, const Value& rhs, Value& result);

    template <Op operation> bool execute_bitwise_instruction(Stack& stack, int& ip, Instruction instruction);

    template <Op operation> bool unary_impl(const Value& operand, Value& result);

    template <Op operation> bool execute_unary_instruction(Stack& stack, int& ip, Instruction instruction);

    template <Op operation> bool compare_impl(const Value& lhs, const Value& rhs, Value& result);

    template <Op operation> bool execute_comparison_instruction(Stack& stack, int& ip, Instruction instruction);

    bool check_call_depth(Thread& thread);

public:
    VM();
    VM(const VM&) = delete;
    VM& operator=(const VM&) = delete;

    ~VM();

    Thread* current_thread() noexcept { return active_thread; }

    const Thread* current_thread() const noexcept { return active_thread; }

    std::size_t call_depth_limit() const noexcept { return call_depth_limit_value; }

    // Includes the chunk and CFunction frames; changing this affects all threads in this VM.
    void set_call_depth_limit(std::size_t limit);

    std::FILE* input() const noexcept { return input_file; }

    std::FILE* output() const noexcept { return output_file; }

    std::FILE* error_output() const noexcept { return error_file; }

    void set_input(std::FILE* file);

    void set_output(std::FILE* file);

    void set_error_output(std::FILE* file);

    template <typename T, typename... Args>
    typename std::enable_if<std::is_base_of<Object, T>::value, T*>::type allocate(Args&&... args) {
        return gc.allocate<T>(std::forward<Args>(args)...);
    }

    template <typename T, typename... Args>
    typename std::enable_if<std::is_base_of<Object, T>::value, T*>::type allocate_extra(std::size_t extra_size,
        Args&&... args) {
        return gc.allocate_extra<T>(extra_size, std::forward<Args>(args)...);
    }

    Value make_string(std::string_view string);

    StringValue make_string_value(std::string_view string);

    CompiledUnit* pack_compiled_unit(const CompiledUnitBuilder& builder);

    Value make_function(CompiledUnit* unit, std::size_t function, std::uint64_t entry = 0);

    Value make_c_function(CFunction function, std::size_t arity = 0) {
        return Value::from_function(allocate_extra<ClosureObject>(0, function, arity));
    }

    // Create a CFunction closure with closed captures. The captures are copied
    // into GC-managed UpvalueObjects and are available through the current
    // thread's current_closure().
    Value make_c_function(CFunction function, std::size_t arity, const Value* captures, std::size_t capture_count);

    ClassObject* make_class(const StringValue& name, bool newable = true);

    ClassObject* type_of(const Value& value) const noexcept;

    bool is_instance_of(const Value& value, const ClassObject* class_value) const noexcept;

    const Value* find_global_value(const StringValue& name) const { return find_value_field(globals, name); }

    const Value* find_global_value(const StringValue& name, std::size_t hash) const {
        return find_value_field(globals, name.as_value(), hash);
    }

    const Value* find_global(std::string_view name) const { return find_value_field(globals, name); }

    void define_global(std::string_view name, const Value& value);

    int loadstring(std::string_view source, std::string_view source_name = {}, bool include_debug_info = true);

    int loadfile(std::string_view filename, bool include_debug_info = true);

    // Save a compiled chunk closure, or load one without executing it.
    void save_bytecode_file(int chunk_slot, std::string_view filename);
    int load_bytecode_file(std::string_view filename);

    // Relative import names search the caller's file directory, these host
    // directories in insertion order, then the standard module directory.
    // Paths are captured as absolute paths when configured.
    void add_import_directory(std::string_view directory);

    void clear_import_directories() noexcept { import_directories.clear(); }

    // Empty disables the final search directory. The default is the
    // executable's adjacent "modules" directory where supported.
    void set_standard_module_directory(std::string_view directory);

    // Called by the global import CFunction while its frame is active.
    // Writes the cached or newly produced results to that CFunction's locals.
    bool import_module(std::string_view request, int& result_count);

    ErrorObject* make_error(std::string_view message);

    ErrorObject* make_error(const Thread& thread, std::string_view message);

    void attach_error_trace(ErrorObject& error, const Thread& thread, int instruction);

    bool is_error(const Value& value) const noexcept;

    void retain_host_value(const Value& value);

    void release_host_value(const Value& value) noexcept;

    void release_all_host_values() noexcept { retained_host_values.clear(); }

    Thread* create_thread(ClosureObject* closure);

    Thread* create_thread(const Value& function) {
        return function.is_function() ? create_thread(function.as_closure()) : nullptr;
    }

    UpvalueObject* capture_upvalue(std::size_t stack_index);

    const Value& read_upvalue(const UpvalueObject& upvalue) {
        return upvalue.is_open() ? upvalue.open.thread->stack.at(static_cast<int>(upvalue.open.stack_index))
                                 : upvalue.closed;
    }

    void write_upvalue(UpvalueObject& upvalue, const Value& value) {
        if (upvalue.is_open()) {
            upvalue.open.thread->stack.set_at(static_cast<int>(upvalue.open.stack_index), value);
        } else {
            upvalue.set_closed(value);
        }
    }

    void close_upvalues(std::size_t first_stack_index);

    void close_upvalues(Thread& thread, std::size_t first_stack_index);

    ClosureObject* instantiate_closure(CompiledUnit* unit, std::size_t function);

    bool begin_code_call(Thread& thread, int base, int return_slot, int nargs, ClosureObject* closure);

    bool begin_c_function_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs);

    bool begin_closure_call(Thread& thread, int base, int return_slot, ClosureObject* closure, int nargs);

    bool begin_value_call(Thread& thread, int base, int return_slot, const Value& callee, int nargs);

    void move_stack_values(Thread& thread, int source, int destination, int count);

    void finish_code_return(Thread& thread, int source, int count);

    void finish_code_vararg_return(Thread& thread, int source, int fixed_count);

    void unwind_calls(std::size_t call_depth);

    void run_until(std::size_t call_depth);

    int push_compiled_closure(CompiledUnit* unit, std::size_t function, std::uint64_t entry = 0);

    // 调用宿主栈上的函数值。参数紧跟函数，但调用区间不必位于栈顶；
    // 调用完成后，函数和参数会被实际返回值替换，后面的值保持不变。
    // 因此多个 compile 结果可以同时留在栈上，并按任意顺序调用。
    bool call(int function_slot, int nargs = 0);

    // Called only by a running CFunction. The callable and its arguments must form the top stack range.
    // On success that range is replaced by every actual return value.
    // On a C++ exception the range is removed and the caller frame is restored before rethrowing.
    bool call_from_c_function(int function_slot, int nargs, int& result_count);

    // Resolve the same callable iterator protocol used by `for ... in ...`.
    // `iterator` retains the state value and `callable` is the closure invoked
    // for each step. Iterator factories are called synchronously.
    bool prepare_iterator(const Value& iterable, Value& iterator, Value& callable);

    // Apply the same field/method and __get/__set rules as script member
    // access. These helpers may synchronously execute script metamethods.
    bool get_member(const Value& receiver, const Value& key, Value& result);

    bool set_member(const Value& receiver, const Value& key, const Value& value);

    // Shared by bytecode and embedding member calls; may invoke __get.
    // A declared method slot injects receiver, including field overrides.
    bool resolve_member_call(const Value& receiver, const StringValue& name, Value& callable, bool& pass_receiver);

    // Evaluate a comparison using Object binary metamethods when present, then
    // fall back to the built-in numeric, string, and identity comparison rules.
    bool compare(Op op, const Value& lhs, const Value& rhs, Value& result);

    // Shared order comparison for object metamethods and native containers.
    // Unordered preserves the built-in NaN comparison behavior.
    bool compare_order(const Value& lhs, const Value& rhs, ComparisonOrder& order);

    // Evaluate arithmetic using the built-in numeric fast path or an Object
    // binary metamethod when either operand is an Object instance.
    bool arithmetic(Op op, const Value& lhs, const Value& rhs, Value& result);

    // Evaluate integer bitwise and unary operations using the same built-in
    // and Object metamethod rules as bytecode instructions.
    bool bitwise(Op op, const Value& lhs, const Value& rhs, Value& result);

    bool unary(Op op, const Value& operand, Value& result);

    // __bool must return Bool; other values retain the built-in conversion rules.
    bool to_bool(const Value& value, bool& result);

    // Run a fresh thread to completion. On success its return values are
    // appended to the caller thread's stack and result_count reports how many.
    // A runtime failure remains in thread.error and does not overwrite the
    // caller thread's error.
    bool run(Thread* thread, int& result_count);
};

} // namespace alang
