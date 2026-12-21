#pragma once

#include "alang/parser.h"
#include "alang/vm.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace alang {

class CompileError : public std::runtime_error {
public:
    explicit CompileError(const std::string& message) : std::runtime_error(message) {}
};

// Persistent REPL names are separate from VM globals. Their values are kept
// in the environment object supplied to each REPL chunk.
class ReplState {
public:
    bool contains(std::string_view name) const { return variables.find(std::string(name)) != variables.end(); }

private:
    friend class Compiler;
    std::unordered_set<std::string> variables;
};

class Compiler {
public:
    explicit Compiler(VM& vm) : vm(vm) {}

    // 每次编译产生一个独立、无命名形参的变参 chunk closure，并将其压到 VM 栈顶。
    // 返回值是 closure 的绝对栈位置；Compiler 可以继续编译后续 chunk。
    int compile(const StatementList& statements, std::string_view source_name = "<input>");

    int compile(const Statement& statement, std::string_view source_name = "<input>");

    // 单独编译表达式时，chunk 返回该表达式的值，便于宿主直接求值。
    int compile(const Expr& expression, std::string_view source_name = "<input>");

    int compile_repl(const StatementList& statements, ReplState& state, std::string_view source_name = "<repl>");

    int compile_repl(const Expr& expression, ReplState& state, std::string_view source_name = "<repl>");

    const std::vector<std::string>& repl_declarations() const noexcept { return new_repl_variables; }

private:
    void compile_statement(const Statement& statement);

    void compile_statements(const StatementList& statements);

    struct LocalScope {
        std::unordered_map<std::string, int> locals;
        std::vector<std::size_t> debug_locals;
        std::size_t capture_state;
        int register_base;
    };

    struct LocalRef {
        int index;
        std::size_t scope_index;
    };

    struct LoopContext {
        std::size_t continue_target;
        std::size_t retained_scope_count;
        std::vector<std::size_t> break_jumps;
    };

    struct PendingReturn {
        std::size_t position;
        Instruction instruction;
        std::vector<std::size_t> capture_states;
        std::optional<std::size_t> close_position;
    };

    struct FunctionContext {
        FunctionContext* parent;
        bool is_function;
        std::size_t function;
        std::vector<LocalScope> scopes;
        std::vector<UpvalueDescriptor> upvalues;
        std::vector<std::string> upvalue_names;
        std::vector<LoopContext> loops;
        std::vector<std::optional<int>> captured_registers;
        std::vector<PendingReturn> returns;
        std::unordered_map<std::string, int> constants;
        bool variadic{false};
        int local_register_top{0};
        int next_register{0};
        int max_register_top{0};

        FunctionContext(FunctionContext* parent, bool is_function, std::size_t function)
            : parent(parent), is_function(is_function), function(function) {
            captured_registers.push_back(std::nullopt);
            scopes.push_back({{}, {}, 0, 0});
        }
    };

    enum class VariableKind { Local, Upvalue, Repl, Global };

    struct VariableRef {
        VariableKind kind;
        int index;
    };

    template <typename EmitBody> int compile_chunk(std::string_view source_name, EmitBody emit_body) {
        if (active_context != nullptr) {
            throw CompileError("compiler is already compiling a chunk");
        }
        current_line = 1;
        last_source_line = 1;

        CompiledUnit* compiled = vm.allocate<CompiledUnit>();
        auto compiled_root = vm.gc.root(compiled);
        compiled->source_name = vm.make_string_value(source_name);
        active_unit = compiled;
        FunctionPrototype& prototype = compiled->function_prototypes.front();
        prototype.arity = repl_state == nullptr ? 0 : 1;
        prototype.variadic = true;
        FunctionContext root(nullptr, true, 0);
        root.variadic = true;
        active_context = &root;
        try {
            if (repl_state != nullptr) {
                const int environment = allocate_local_register();
                root.scopes.front().locals.emplace(std::string(REPL_ENVIRONMENT_LOCAL), environment);
            }
            emit_body();
            emit_null_return();
            finalize_returns();
            close_function_debug_info();
            prototype.stack_size = static_cast<std::size_t>(root.max_register_top);
            active_context = nullptr;
            active_unit = nullptr;
            return vm.push_compiled_closure(compiled, 0);
        } catch (const CompileError& error) {
            active_context = nullptr;
            active_unit = nullptr;
            throw CompileError(std::string(source_name) + ":" + std::to_string(last_source_line) + ": " + error.what());
        } catch (...) {
            active_context = nullptr;
            active_unit = nullptr;
            throw;
        }
    }

    FunctionPrototype& active_prototype();

    const FunctionPrototype& active_prototype() const;

    std::vector<Instruction>& active_code();

    int allocate_register();

    int allocate_registers(std::size_t count);

    int allocate_local_register();

    void restore_register_top(int top);

    void release_temporaries();

    int add_constant(Value value);

    int add_string_constant(std::string_view value);

    std::size_t emit(Instruction instruction);

    void record_local_debug_info(std::string_view name, int slot);

    void close_scope_debug_info(LocalScope& scope);

    void close_function_debug_info();

    void begin_scope();

    void end_scope();

    void compile_scoped_statements(const StatementList& statements);

    std::optional<int> first_captured_register(const std::vector<std::size_t>& capture_states) const;

    void emit_close_for_scope_exit(std::size_t retained_scope_count);

    void emit_return(Instruction instruction);

    void finalize_returns();

    std::size_t emit_test_jump(Op test, int source);

    void patch_jump(std::size_t position, std::size_t target);

    int add_upvalue(FunctionContext& context, bool from_local, int index, std::string_view name);

    std::optional<LocalRef> find_local(FunctionContext& context, std::string_view name);

    // 向父上下文逐级解析。祖先变量会经由每个中间函数的 upvalue 接力，
    // 即使中间函数自己不读取该变量，也能支持任意层级的闭包捕获。
    int resolve_upvalue(FunctionContext& context, std::string_view name);

    std::optional<VariableRef> resolve_variable(std::string_view name);

    bool is_repl_root_scope() const noexcept;

    bool is_repl_variable(std::string_view name) const;

    void declare_repl_variable(std::string_view name);

    int compile_repl_environment(int destination = -1);

    void set_repl_variable(std::string_view name, int source);

    int compile_expr(const Expr& expression);

    void compile_expr_into(const Expr& expression, int destination);

    int compile_expr_raw(const Expr& expression, int destination = -1);

    int compile_literal(const LiteralExpr& expression, int destination);

    int compile_identifier(std::string_view name, int destination = -1);

    int compile_varargs(int destination);

    int compile_new(const NewExpr& expression, int destination);

    int compile_object(const ObjectExpr& expression, int destination);

    int compile_unary(const UnaryExpr& expression, int destination);

    int compile_binary(const BinaryExpr& expression, int destination);

    int compile_logical(const BinaryExpr& expression, int destination);

    int compile_member(const MemberExpr& expression, int destination);

    int compile_index(const IndexExpr& expression, int destination);

    int compile_member_call(const MemberExpr& member, const std::vector<std::unique_ptr<Expr>>& argument_expressions,
        std::size_t result_count, bool adjust_results = true);

    int compile_call(const CallExpr& expression, std::size_t result_count = 1, bool adjust_results = true);

    std::vector<int> compile_value_list(const std::vector<std::unique_ptr<Expr>>& expressions,
        std::size_t requested_count);

    void compile_var_decl(const VarDeclStatement& statement);

    void compile_assignment(const AssignStatement& statement);

    void compile_member_assignment(const MemberAssignStatement& statement);

    void compile_index_assignment(const IndexAssignStatement& statement);

    void compile_if(const IfStatement& statement);

    void compile_while(const WhileStatement& statement);

    void compile_for(const ForStatement& statement);

    void compile_break();

    void compile_continue();

    void emit_null_return();

    void compile_return(const ReturnStatement& statement);

    void compile_yield(const YieldStatement& statement);

    void compile_closure_into(int destination, const std::vector<std::string>& parameters, bool variadic,
        const StatementList& body, std::string_view name = {});

    std::size_t compile_function_prototype(const std::vector<std::string>& parameters, bool variadic,
        const StatementList& body, std::string_view name = {});

    int compile_function_expression(const FunctionExpr& expression, int destination, std::string_view name = {});

    ClassMethodPrototype compile_class_method(const ClassMethod& method, std::string_view class_name);

    void compile_class_definition(const ClassDefinitionStatement& statement);

    VM& vm;
    static constexpr std::string_view REPL_ENVIRONMENT_LOCAL = "@repl_environment";
    CompiledUnit* active_unit{nullptr};
    FunctionContext* active_context{nullptr};
    ReplState* repl_state{nullptr};
    std::unordered_set<std::string> pending_repl_variables;
    std::vector<std::string> new_repl_variables;
    std::size_t current_line{1};
    std::size_t last_source_line{1};
};

} // namespace alang
