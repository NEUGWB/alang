#pragma once

#include "parser.h"
#include "vm.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace alang {

class CompileError : public std::runtime_error {
public:
    explicit CompileError(const std::string& message) : std::runtime_error(message) {}
};

class Compiler {
public:
    explicit Compiler(VM& vm) : vm_(vm) {}

    // 每次编译产生一个独立的零参数 chunk closure，并将其压到 VM 栈顶。
    // 返回值是 closure 的绝对栈位置；Compiler 可以继续编译后续 chunk。
    int compile(const StatementList& statements) {
        return compile_chunk([&] { compile_statements(statements); });
    }

    int compile(const Statement& statement) {
        return compile_chunk([&] { compile_statement(statement); });
    }

    // 单独编译表达式时，chunk 返回该表达式的值，便于宿主直接求值。
    int compile(const Expr& expression) {
        return compile_chunk([&] {
            emit(iReturnValue(compile_expr(expression)));
        });
    }

private:
    void compile_statement(const Statement& statement) {
        switch (statement.type) {
            case StatementType::VarDecl:
                compile_var_decl(static_cast<const VarDeclStatement&>(statement)); return;
            case StatementType::Assign:
                compile_assignment(static_cast<const AssignStatement&>(statement)); return;
            case StatementType::MemberAssign:
                compile_member_assignment(
                    static_cast<const MemberAssignStatement&>(statement));
                return;
            case StatementType::If:
                compile_if(static_cast<const IfStatement&>(statement)); return;
            case StatementType::While:
                compile_while(static_cast<const WhileStatement&>(statement)); return;
            case StatementType::Break: compile_break(); return;
            case StatementType::Continue: compile_continue(); return;
            case StatementType::ClassDefinition:
                compile_class_definition(
                    static_cast<const ClassDefinitionStatement&>(statement));
                return;
            case StatementType::Return:
                compile_return(static_cast<const ReturnStatement&>(statement)); return;
            case StatementType::Expression:
                (void)compile_expr(
                    *static_cast<const ExpressionStatement&>(statement).expression);
                return;
        }
        throw CompileError("unknown statement type");
    }

    void compile_statements(const StatementList& statements) {
        for (const std::unique_ptr<Statement>& statement : statements) {
            compile_statement(*statement);
        }
    }

    struct LoopContext {
        std::size_t continue_target;
        std::vector<std::size_t> break_jumps;
    };

    struct FunctionContext {
        FunctionContext* parent;
        bool is_function;
        std::unordered_map<std::string, int> locals;
        std::vector<UpvalueDescriptor> upvalues;
        std::vector<LoopContext> loops;
        int next_register{0};

        FunctionContext(FunctionContext* parent, bool is_function)
            : parent(parent), is_function(is_function) {}
    };

    enum class VariableKind { Local, Upvalue, Global };

    struct VariableRef {
        VariableKind kind;
        int index;
    };

    struct CompileCheckpoint {
        std::size_t code;
        std::size_t constants;
        std::size_t functions;
        std::size_t classes;
        std::size_t member_sites;
        std::size_t global_names;
    };

    CompileCheckpoint checkpoint() const noexcept {
        return {
            vm_.code.size(),
            vm_.constants.size(),
            vm_.function_prototypes.size(),
            vm_.class_prototypes.size(),
            vm_.member_sites.size(),
            vm_.global_names.size(),
        };
    }

    void rollback(const CompileCheckpoint& saved) noexcept {
        for (std::size_t i = saved.constants; i < vm_.constants.size(); ++i) {
            vm_.constants[i].release();
        }
        vm_.code.resize(saved.code);
        vm_.constants.resize(saved.constants);
        vm_.function_prototypes.resize(saved.functions);
        vm_.class_prototypes.resize(saved.classes);
        vm_.member_sites.resize(saved.member_sites);
        vm_.global_names.resize(saved.global_names);
    }

    template <typename EmitBody>
    int compile_chunk(EmitBody emit_body) {
        if (context_ != nullptr) {
            throw CompileError("compiler is already compiling a chunk");
        }

        const CompileCheckpoint saved = checkpoint();
        const std::uint64_t entry = static_cast<std::uint64_t>(vm_.code.size());
        FunctionContext root(nullptr, true);
        context_ = &root;
        try {
            emit_body();
            emit_null_return();
            context_ = nullptr;
            return vm_.push_closure(entry, 0);
        } catch (...) {
            context_ = nullptr;
            rollback(saved);
            throw;
        }
    }

    int allocate_register() {
        if (context_->next_register > static_cast<int>(MASK_A)) {
            throw CompileError("too many VM local registers");
        }
        return context_->next_register++;
    }

    int add_constant(Value value) {
        if (vm_.constants.size() > MASK_Bx) {
            value.release();
            throw CompileError("too many constants");
        }
        vm_.constants.push_back(value);
        return static_cast<int>(vm_.constants.size() - 1);
    }

    int add_member_site(std::string_view name, std::size_t argument_count) {
        for (std::size_t i = 0; i < vm_.member_sites.size(); ++i) {
            const MemberSite& site = vm_.member_sites[i];
            if (site.name == name && site.argument_count == argument_count) {
                return static_cast<int>(i);
            }
        }
        if (vm_.member_sites.size() > MASK_C) {
            throw CompileError("too many member access sites");
        }
        vm_.member_sites.push_back({std::string(name), argument_count});
        return static_cast<int>(vm_.member_sites.size() - 1);
    }

    int add_global_name(std::string_view name) {
        for (std::size_t i = 0; i < vm_.global_names.size(); ++i) {
            if (vm_.global_names[i] == name) return static_cast<int>(i);
        }
        if (vm_.global_names.size() > MASK_Bx) {
            throw CompileError("too many global references");
        }
        vm_.global_names.emplace_back(name);
        return static_cast<int>(vm_.global_names.size() - 1);
    }

    std::size_t emit(Instruction instruction) {
        vm_.code.push_back(instruction);
        return vm_.code.size() - 1;
    }

    void patch_jump(std::size_t position, Op op, int source, std::size_t target) {
        if (target > MASK_Bx) throw CompileError("jump target is too large");
        vm_.code[position] = makeABx(op, source, static_cast<int>(target));
    }

    void patch_jump(std::size_t position, std::size_t target) {
        if (target > MASK_Bx) throw CompileError("jump target is too large");
        vm_.code[position] = iJump(static_cast<int>(target));
    }

    int add_upvalue(FunctionContext& context, bool from_local, int index) {
        for (std::size_t i = 0; i < context.upvalues.size(); ++i) {
            const UpvalueDescriptor& existing = context.upvalues[i];
            if (existing.from_local == from_local &&
                existing.index == static_cast<std::uint16_t>(index)) {
                return static_cast<int>(i);
            }
        }
        if (index < 0 || index > std::numeric_limits<std::uint16_t>::max()) {
            throw CompileError("upvalue source index is too large");
        }
        if (context.upvalues.size() > MASK_B) {
            throw CompileError("too many upvalues in function");
        }
        context.upvalues.push_back(
            {from_local, static_cast<std::uint16_t>(index)});
        return static_cast<int>(context.upvalues.size() - 1);
    }

    // 向父上下文逐级解析。祖先变量会经由每个中间函数的 upvalue 接力，
    // 即使中间函数自己不读取该变量，也能支持任意层级的闭包捕获。
    int resolve_upvalue(FunctionContext& context, std::string_view name) {
        if (context.parent == nullptr) return -1;
        const auto parent_local = context.parent->locals.find(std::string(name));
        if (parent_local != context.parent->locals.end()) {
            return add_upvalue(context, true, parent_local->second);
        }
        const int parent_upvalue = resolve_upvalue(*context.parent, name);
        return parent_upvalue < 0
            ? -1
            : add_upvalue(context, false, parent_upvalue);
    }

    std::optional<VariableRef> resolve_variable(std::string_view name) {
        const auto local = context_->locals.find(std::string(name));
        if (local != context_->locals.end()) {
            return VariableRef{VariableKind::Local, local->second};
        }
        if (context_->is_function) {
            const int upvalue = resolve_upvalue(*context_, name);
            if (upvalue >= 0) {
                return VariableRef{VariableKind::Upvalue, upvalue};
            }
        }
        if (vm_.find_global(std::string(name)) != nullptr) {
            return VariableRef{VariableKind::Global, add_global_name(name)};
        }
        return std::nullopt;
    }

    int compile_expr(const Expr& expression) {
        switch (expression.type) {
            case ExprType::Literal:
                return compile_literal(static_cast<const LiteralExpr&>(expression));
            case ExprType::Identifier:
                return compile_identifier(static_cast<const IdentifierExpr&>(expression).name);
            case ExprType::New:
                return compile_new(static_cast<const NewExpr&>(expression));
            case ExprType::Function:
                return compile_function_expression(
                    static_cast<const FunctionExpr&>(expression));
            case ExprType::Unary:
                return compile_unary(static_cast<const UnaryExpr&>(expression));
            case ExprType::Binary:
                return compile_binary(static_cast<const BinaryExpr&>(expression));
            case ExprType::Member:
                return compile_member(static_cast<const MemberExpr&>(expression));
            case ExprType::Call:
                return compile_call(static_cast<const CallExpr&>(expression));
        }
        throw CompileError("unknown expression type");
    }

    int compile_literal(const LiteralExpr& expression) {
        Value value = Value::null();
        if (std::holds_alternative<bool>(expression.value)) {
            value = Value(std::get<bool>(expression.value));
        } else if (std::holds_alternative<std::int64_t>(expression.value)) {
            value = Value(std::get<std::int64_t>(expression.value));
        } else if (std::holds_alternative<double>(expression.value)) {
            value = Value(std::get<double>(expression.value));
        } else if (std::holds_alternative<std::string>(expression.value)) {
            value = Value::from_string(std::get<std::string>(expression.value));
        }
        const int destination = allocate_register();
        emit(iLoadConst(destination, add_constant(value)));
        return destination;
    }

    int compile_identifier(std::string_view name) {
        const std::optional<VariableRef> variable = resolve_variable(name);
        if (!variable) {
            throw CompileError("undefined variable '" + std::string(name) + "'");
        }
        if (variable->kind == VariableKind::Local) return variable->index;
        const int destination = allocate_register();
        if (variable->kind == VariableKind::Upvalue) {
            emit(iGetUpvalue(destination, variable->index));
        } else {
            emit(iGetGlobal(destination, variable->index));
        }
        return destination;
    }

    int compile_new(const NewExpr& expression) {
        const int class_value = compile_identifier(expression.class_variable);
        const int destination = allocate_register();
        emit(iNewObject(destination, class_value));
        return destination;
    }

    int compile_unary(const UnaryExpr& expression) {
        const int operand = compile_expr(*expression.operand);
        const int destination = allocate_register();
        if (expression.op == "+") emit(iPos(destination, operand));
        else if (expression.op == "-") emit(iNeg(destination, operand));
        else if (expression.op == "~") emit(iBitNot(destination, operand));
        else if (expression.op == "!") emit(iNot(destination, operand));
        else throw CompileError("unsupported unary operator '" + expression.op + "'");
        return destination;
    }

    int compile_binary(const BinaryExpr& expression) {
        if (expression.op == "and" || expression.op == "or") {
            return compile_logical(expression);
        }
        const int left = compile_expr(*expression.left);
        const int right = compile_expr(*expression.right);
        const int destination = allocate_register();
        const std::string& op = expression.op;
        if (op == "+") emit(iAdd(destination, left, right));
        else if (op == "-") emit(iSub(destination, left, right));
        else if (op == "*") emit(iMul(destination, left, right));
        else if (op == "/") emit(iDiv(destination, left, right));
        else if (op == "//") emit(iIDiv(destination, left, right));
        else if (op == "%") emit(iMod(destination, left, right));
        else if (op == "&") emit(iBitAnd(destination, left, right));
        else if (op == "|") emit(iBitOr(destination, left, right));
        else if (op == "~") emit(iBitXor(destination, left, right));
        else if (op == "<<") emit(iShl(destination, left, right));
        else if (op == ">>") emit(iShr(destination, left, right));
        else if (op == "..") emit(iConcat(destination, left, right));
        else if (op == "==") emit(iEq(destination, left, right));
        else if (op == "!=") emit(iNe(destination, left, right));
        else if (op == "<") emit(iLt(destination, left, right));
        else if (op == "<=") emit(iLe(destination, left, right));
        else if (op == ">") emit(iGt(destination, left, right));
        else if (op == ">=") emit(iGe(destination, left, right));
        else throw CompileError("unsupported binary operator '" + op + "'");
        return destination;
    }

    int compile_logical(const BinaryExpr& expression) {
        const int left = compile_expr(*expression.left);
        const int destination = allocate_register();
        emit(iToBool(destination, left));
        const Op jump_op = expression.op == "and" ? Op::JumpIfFalse : Op::JumpIfTrue;
        const std::size_t jump = emit(makeABx(jump_op, destination, 0));
        const int right = compile_expr(*expression.right);
        emit(iToBool(destination, right));
        patch_jump(jump, jump_op, destination, vm_.code.size());
        return destination;
    }

    int compile_member(const MemberExpr& expression) {
        const int receiver = compile_expr(*expression.object);
        const int destination = allocate_register();
        const int site = add_member_site(expression.name, 0);
        emit(iGetMember(destination, receiver, site));
        return destination;
    }

    int compile_member_call(
        const MemberExpr& member,
        const std::vector<std::unique_ptr<Expr>>& argument_expressions,
        std::size_t result_count) {
        if (argument_expressions.size() > MASK_C) {
            throw CompileError("too many member arguments");
        }

        const int receiver = compile_expr(*member.object);
        std::vector<int> arguments;
        arguments.reserve(argument_expressions.size());
        for (const std::unique_ptr<Expr>& argument : argument_expressions) {
            arguments.push_back(compile_expr(*argument));
        }

        // base 同时保存 receiver 和返回值；显式参数从 base+1 开始。
        // 这样方法可直接把 base 当作 this，无需在运行时后移参数。
        const std::size_t span = std::max<std::size_t>(
            1 + arguments.size(), std::max<std::size_t>(1, result_count));
        const int base = allocate_register();
        for (std::size_t i = 1; i < span; ++i) allocate_register();
        emit(iMove(base, receiver));
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            emit(iMove(base + 1 + static_cast<int>(i), arguments[i]));
        }
        const int site = add_member_site(member.name, arguments.size());
        emit(iCallMember(base, base, site));
        emit(iAdjustResults(base, static_cast<int>(result_count)));
        return base;
    }

    int compile_call(const CallExpr& expression, std::size_t result_count = 1) {
        if (expression.arguments.size() > MASK_C) {
            throw CompileError("too many function arguments");
        }
        if (expression.callee->type == ExprType::Member) {
            return compile_member_call(
                static_cast<const MemberExpr&>(*expression.callee),
                expression.arguments,
                result_count);
        }
        const int function = compile_expr(*expression.callee);
        std::vector<int> arguments;
        arguments.reserve(expression.arguments.size());
        for (const std::unique_ptr<Expr>& argument : expression.arguments) {
            arguments.push_back(compile_expr(*argument));
        }
        const std::size_t span = std::max<std::size_t>(
            arguments.size(), std::max<std::size_t>(1, result_count));
        const int base = allocate_register();
        for (std::size_t i = 1; i < span; ++i) allocate_register();
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            emit(iMove(base + static_cast<int>(i), arguments[i]));
        }
        emit(iCallValue(base, function, static_cast<int>(arguments.size())));
        emit(iAdjustResults(base, static_cast<int>(result_count)));
        return base;
    }

    std::vector<int> compile_value_list(
        const std::vector<std::unique_ptr<Expr>>& expressions,
        std::size_t requested_count) {
        std::vector<int> values;
        values.reserve(requested_count);

        for (std::size_t i = 0; i < expressions.size(); ++i) {
            const Expr& expression = *expressions[i];
            const bool expanding_call =
                i + 1 == expressions.size() && expression.type == ExprType::Call;
            const std::size_t remaining = requested_count > values.size()
                ? requested_count - values.size()
                : 0;
            const std::size_t produced = expanding_call ? remaining : 1;
            const int first = expanding_call
                ? compile_call(static_cast<const CallExpr&>(expression), produced)
                : compile_expr(expression);

            const std::size_t kept = std::min(produced, remaining);
            for (std::size_t j = 0; j < kept; ++j) {
                // 赋值开始前先复制每个右值，避免 a,b=b,a 之类的覆盖。
                const int snapshot = allocate_register();
                emit(iMove(snapshot, first + static_cast<int>(j)));
                values.push_back(snapshot);
            }
        }

        if (values.size() < requested_count) {
            const int null_value = allocate_register();
            emit(iLoadConst(null_value, add_constant(Value::null())));
            while (values.size() < requested_count) {
                values.push_back(null_value);
            }
        }
        return values;
    }

    void compile_var_decl(const VarDeclStatement& statement) {
        if (context_->locals.find(statement.name) != context_->locals.end()) {
            throw CompileError("variable '" + statement.name + "' is already declared");
        }
        const int variable = allocate_register();

        if (statement.initializer->type == ExprType::Function) {
            // 函数变量先进入当前作用域，使命名语法糖与显式匿名函数赋值
            // 使用同一种 AST，同时仍能在函数体中递归引用自身。
            context_->locals.emplace(statement.name, variable);
            const auto& function =
                static_cast<const FunctionExpr&>(*statement.initializer);
            compile_closure_into(variable, function.parameters, function.body);
            return;
        }

        const int initializer = compile_expr(*statement.initializer);
        emit(iMove(variable, initializer));
        context_->locals.emplace(statement.name, variable);
    }

    void compile_assignment(const AssignStatement& statement) {
        std::vector<VariableRef> variables;
        variables.reserve(statement.names.size());
        for (const std::string& name : statement.names) {
            const std::optional<VariableRef> variable = resolve_variable(name);
            if (!variable) throw CompileError("undefined variable '" + name + "'");
            if (variable->kind == VariableKind::Global) {
                throw CompileError("cannot assign to global '" + name + "'");
            }
            variables.push_back(*variable);
        }

        const std::vector<int> values =
            compile_value_list(statement.values, variables.size());
        for (std::size_t i = 0; i < variables.size(); ++i) {
            if (variables[i].kind == VariableKind::Local) {
                emit(iMove(variables[i].index, values[i]));
            } else if (variables[i].kind == VariableKind::Upvalue) {
                emit(iSetUpvalue(variables[i].index, values[i]));
            }
        }
    }

    void compile_member_assignment(const MemberAssignStatement& statement) {
        const int receiver = compile_expr(*statement.object);
        const int value = compile_expr(*statement.value);
        const int site = add_member_site(statement.name, 0);
        emit(iSetMember(receiver, value, site));
    }

    void compile_if(const IfStatement& statement) {
        std::vector<std::size_t> exit_jumps;
        for (const IfBranch& branch : statement.branches) {
            const int condition = compile_expr(*branch.condition);
            const int boolean = allocate_register();
            emit(iToBool(boolean, condition));
            const std::size_t next_branch = emit(iJumpIfFalse(boolean, 0));
            compile_statements(branch.body);
            exit_jumps.push_back(emit(iJump(0)));
            patch_jump(next_branch, Op::JumpIfFalse, boolean, vm_.code.size());
        }
        if (statement.else_body) compile_statements(*statement.else_body);
        for (const std::size_t jump : exit_jumps) patch_jump(jump, vm_.code.size());
    }

    void compile_while(const WhileStatement& statement) {
        const std::size_t condition_start = vm_.code.size();
        const int condition = compile_expr(*statement.condition);
        const int boolean = allocate_register();
        emit(iToBool(boolean, condition));
        const std::size_t exit_jump = emit(iJumpIfFalse(boolean, 0));
        context_->loops.push_back({condition_start, {}});
        try {
            compile_statements(statement.body);
        } catch (...) {
            context_->loops.pop_back();
            throw;
        }
        const std::size_t continue_jump = emit(iJump(0));
        patch_jump(continue_jump, condition_start);
        const std::size_t loop_end = vm_.code.size();
        patch_jump(exit_jump, Op::JumpIfFalse, boolean, loop_end);
        for (const std::size_t jump : context_->loops.back().break_jumps) {
            patch_jump(jump, loop_end);
        }
        context_->loops.pop_back();
    }

    void compile_break() {
        if (context_->loops.empty()) {
            throw CompileError("'break' can only be used inside a while loop");
        }
        context_->loops.back().break_jumps.push_back(emit(iJump(0)));
    }

    void compile_continue() {
        if (context_->loops.empty()) {
            throw CompileError("'continue' can only be used inside a while loop");
        }
        const std::size_t jump = emit(iJump(0));
        patch_jump(jump, context_->loops.back().continue_target);
    }

    void emit_null_return() {
        emit(iReturnValues(0, 0));
    }

    void compile_return(const ReturnStatement& statement) {
        if (!context_->is_function) {
            throw CompileError("'return' can only be used inside a function");
        }
        const std::vector<int> values =
            compile_value_list(statement.values, statement.values.size());
        if (values.empty()) {
            emit_null_return();
            return;
        }

        const int result_base = allocate_register();
        for (std::size_t i = 1; i < values.size(); ++i) allocate_register();
        for (std::size_t i = 0; i < values.size(); ++i) {
            emit(iMove(result_base + static_cast<int>(i), values[i]));
        }
        emit(iReturnValues(result_base, static_cast<int>(values.size())));
    }

    void compile_closure_into(
        int destination,
        const std::vector<std::string>& parameters,
        const StatementList& body) {
        const std::size_t arity = parameters.size();
        if (arity > MASK_C) {
            throw CompileError("too many function parameters");
        }
        if (vm_.function_prototypes.size() > MASK_Bx) {
            throw CompileError("too many function prototypes");
        }

        const std::size_t skip_body = emit(iJump(0));
        const std::size_t entry = vm_.code.size();
        const std::size_t prototype_index = vm_.function_prototypes.size();
        vm_.function_prototypes.push_back(FunctionPrototype{
            static_cast<std::uint64_t>(entry), arity, {}});
        FunctionContext child(context_, true);
        FunctionContext* outer = context_;
        context_ = &child;
        try {
            for (const std::string& parameter : parameters) {
                if (context_->locals.find(parameter) != context_->locals.end()) {
                    throw CompileError("duplicate function parameter '" + parameter + "'");
                }
                context_->locals.emplace(parameter, allocate_register());
            }
            compile_statements(body);
            emit_null_return();
        } catch (...) {
            context_ = outer;
            throw;
        }
        context_ = outer;
        vm_.function_prototypes[prototype_index].upvalues = std::move(child.upvalues);
        patch_jump(skip_body, vm_.code.size());
        emit(iMakeClosure(destination, static_cast<int>(prototype_index)));
    }

    int compile_function_expression(const FunctionExpr& expression) {
        const int destination = allocate_register();
        compile_closure_into(destination, expression.parameters, expression.body);
        return destination;
    }

    ClassMethodPrototype compile_class_method(const ClassMethod& method) {
        const std::size_t arity = method.parameters.size() + 1;
        if (arity > MASK_C) {
            throw CompileError("too many method parameters");
        }
        if (vm_.function_prototypes.size() > MASK_Bx) {
            throw CompileError("too many function prototypes");
        }

        const std::size_t skip_body = emit(iJump(0));
        const std::uint64_t entry = static_cast<std::uint64_t>(vm_.code.size());
        const std::size_t prototype_index = vm_.function_prototypes.size();
        vm_.function_prototypes.push_back(FunctionPrototype{entry, arity, {}});
        FunctionContext child(context_, true);
        FunctionContext* outer = context_;
        context_ = &child;
        try {
            context_->locals.emplace("this", allocate_register());
            for (const std::string& parameter : method.parameters) {
                if (context_->locals.find(parameter) != context_->locals.end()) {
                    throw CompileError(
                        "duplicate method parameter '" + parameter + "'");
                }
                context_->locals.emplace(parameter, allocate_register());
            }
            compile_statements(method.body);
            emit_null_return();
        } catch (...) {
            context_ = outer;
            throw;
        }
        context_ = outer;
        vm_.function_prototypes[prototype_index].upvalues =
            std::move(child.upvalues);
        patch_jump(skip_body, vm_.code.size());
        return ClassMethodPrototype{method.name, prototype_index};
    }

    void compile_class_definition(const ClassDefinitionStatement& statement) {
        if (context_->locals.find(statement.name) != context_->locals.end()) {
            throw CompileError("variable '" + statement.name + "' is already declared");
        }
        if (vm_.class_prototypes.size() > MASK_Bx) {
            throw CompileError("too many class prototypes");
        }

        std::unordered_map<std::string, bool> member_names;
        for (const ClassMethod& method : statement.methods) {
            if (!member_names.emplace(method.name, true).second) {
                throw CompileError(
                    "duplicate class member '" + method.name + "'");
            }
        }

        // Class 保存方法 ClosureObject。方法可以捕获类定义处的外层变量；
        // 对象状态仍通过 this 上的动态字段访问。
        const int destination = allocate_register();
        ClassPrototype prototype;
        prototype.name = statement.name;
        for (const ClassMethod& method : statement.methods) {
            prototype.methods.push_back(compile_class_method(method));
        }

        const std::size_t prototype_index = vm_.class_prototypes.size();
        vm_.class_prototypes.push_back(std::move(prototype));
        emit(iMakeClass(destination, static_cast<int>(prototype_index)));
        context_->locals.emplace(statement.name, destination);
    }

    VM& vm_;
    FunctionContext* context_{nullptr};
};

} // namespace alang
