#include "alang/compiler.h"

#include <algorithm>
#include <limits>

namespace alang {

int Compiler::compile(const StatementList& statements) {
    return compile_chunk([&] { compile_statements(statements); });
}

int Compiler::compile(const Statement& statement) {
    return compile_chunk([&] { compile_statement(statement); });
}

int Compiler::compile(const Expr& expression) {
    return compile_chunk([&] { emit(iReturnValue(compile_expr(expression))); });
}

void Compiler::compile_statement(const Statement& statement) {
    switch (statement.type) {
        case StatementType::VarDecl:
            compile_var_decl(static_cast<const VarDeclStatement&>(statement));
            return;
        case StatementType::Assign:
            compile_assignment(static_cast<const AssignStatement&>(statement));
            return;
        case StatementType::MemberAssign:
            compile_member_assignment(static_cast<const MemberAssignStatement&>(statement));
            return;
        case StatementType::Block:
            compile_scoped_statements(static_cast<const BlockStatement&>(statement).body);
            return;
        case StatementType::If:
            compile_if(static_cast<const IfStatement&>(statement));
            return;
        case StatementType::While:
            compile_while(static_cast<const WhileStatement&>(statement));
            return;
        case StatementType::Break:
            compile_break();
            return;
        case StatementType::Continue:
            compile_continue();
            return;
        case StatementType::ClassDefinition:
            compile_class_definition(static_cast<const ClassDefinitionStatement&>(statement));
            return;
        case StatementType::Return:
            compile_return(static_cast<const ReturnStatement&>(statement));
            return;
        case StatementType::Expression:
            (void)compile_expr(*static_cast<const ExpressionStatement&>(statement).expression);
            return;
    }
    throw CompileError("unknown statement type");
}

void Compiler::compile_statements(const StatementList& statements) {
    for (const std::unique_ptr<Statement>& statement : statements) {
        compile_statement(*statement);
    }
}

Compiler::CompileCheckpoint Compiler::checkpoint() const noexcept {
    return {
        vm.code.size(),
        vm.constants.size(),
        vm.function_prototypes.size(),
        vm.class_prototypes.size(),
        vm.member_sites.size(),
        vm.global_names.size(),
    };
}

void Compiler::rollback(const CompileCheckpoint& saved) noexcept {
    vm.code.resize(saved.code);
    vm.constants.resize(saved.constants);
    vm.function_prototypes.resize(saved.functions);
    vm.class_prototypes.resize(saved.classes);
    vm.member_sites.resize(saved.member_sites);
    vm.global_names.resize(saved.global_names);
}

int Compiler::allocate_register() {
    if (active_context->next_register > static_cast<int>(MASK_A)) {
        throw CompileError("too many VM local registers");
    }
    return active_context->next_register++;
}

int Compiler::add_constant(Value value) {
    if (vm.constants.size() > MASK_Bx) {
        throw CompileError("too many constants");
    }
    vm.constants.push_back(value);
    return static_cast<int>(vm.constants.size() - 1);
}

int Compiler::add_member_site(std::string_view name, std::size_t argument_count) {
    for (std::size_t i = 0; i < vm.member_sites.size(); ++i) {
        const MemberSite& site = vm.member_sites[i];
        if (site.name == name && site.argument_count == argument_count) {
            return static_cast<int>(i);
        }
    }
    if (vm.member_sites.size() > MASK_C) {
        throw CompileError("too many member access sites");
    }
    vm.member_sites.push_back({std::string(name), argument_count});
    return static_cast<int>(vm.member_sites.size() - 1);
}

int Compiler::add_global_name(std::string_view name) {
    for (std::size_t i = 0; i < vm.global_names.size(); ++i) {
        if (vm.global_names[i] == name)
            return static_cast<int>(i);
    }
    if (vm.global_names.size() > MASK_Bx) {
        throw CompileError("too many global references");
    }
    vm.global_names.emplace_back(name);
    return static_cast<int>(vm.global_names.size() - 1);
}

std::size_t Compiler::emit(Instruction instruction) {
    vm.code.push_back(instruction);
    return vm.code.size() - 1;
}

void Compiler::begin_scope() { active_context->scopes.push_back({{}, std::nullopt}); }

void Compiler::end_scope() {
    LocalScope& scope = active_context->scopes.back();
    if (scope.first_captured_register.has_value()) {
        emit(iCloseUpvalues(*scope.first_captured_register));
    }
    active_context->scopes.pop_back();
}

void Compiler::compile_scoped_statements(const StatementList& statements) {
    begin_scope();
    try {
        compile_statements(statements);
        end_scope();
    } catch (...) {
        active_context->scopes.pop_back();
        throw;
    }
}

void Compiler::emit_close_for_scope_exit(std::size_t retained_scope_count) {
    if (retained_scope_count >= active_context->scopes.size())
        return;
    std::optional<int> first_captured_register;
    for (std::size_t i = retained_scope_count; i < active_context->scopes.size(); ++i) {
        const std::optional<int> captured = active_context->scopes[i].first_captured_register;
        if (captured.has_value() && (!first_captured_register.has_value() || *captured < *first_captured_register)) {
            first_captured_register = captured;
        }
    }
    if (first_captured_register.has_value()) {
        emit(iCloseUpvalues(*first_captured_register));
    }
}

void Compiler::patch_jump(std::size_t position, Op op, int source, std::size_t target) {
    if (target > MASK_Bx)
        throw CompileError("jump target is too large");
    vm.code[position] = makeABx(op, source, static_cast<int>(target));
}

void Compiler::patch_jump(std::size_t position, std::size_t target) {
    if (target > MASK_Bx)
        throw CompileError("jump target is too large");
    vm.code[position] = iJump(static_cast<int>(target));
}

int Compiler::add_upvalue(FunctionContext& context, bool from_local, int index) {
    for (std::size_t i = 0; i < context.upvalues.size(); ++i) {
        const UpvalueDescriptor& existing = context.upvalues[i];
        if (existing.from_local == from_local && existing.index == static_cast<std::uint16_t>(index)) {
            return static_cast<int>(i);
        }
    }
    if (index < 0 || index > std::numeric_limits<std::uint16_t>::max()) {
        throw CompileError("upvalue source index is too large");
    }
    if (context.upvalues.size() > MASK_B) {
        throw CompileError("too many upvalues in function");
    }
    context.upvalues.push_back({from_local, static_cast<std::uint16_t>(index)});
    return static_cast<int>(context.upvalues.size() - 1);
}

std::optional<Compiler::LocalRef> Compiler::find_local(FunctionContext& context, std::string_view name) {
    const std::string key(name);
    for (std::size_t i = context.scopes.size(); i > 0; --i) {
        const auto local = context.scopes[i - 1].locals.find(key);
        if (local != context.scopes[i - 1].locals.end()) {
            return LocalRef{local->second, i - 1};
        }
    }
    return std::nullopt;
}

int Compiler::resolve_upvalue(FunctionContext& context, std::string_view name) {
    if (context.parent == nullptr)
        return -1;
    const std::optional<LocalRef> parent_local = find_local(*context.parent, name);
    if (parent_local.has_value()) {
        LocalScope& scope = context.parent->scopes[parent_local->scope_index];
        if (!scope.first_captured_register.has_value() || parent_local->index < *scope.first_captured_register) {
            scope.first_captured_register = parent_local->index;
        }
        return add_upvalue(context, true, parent_local->index);
    }
    const int parent_upvalue = resolve_upvalue(*context.parent, name);
    return parent_upvalue < 0 ? -1 : add_upvalue(context, false, parent_upvalue);
}

std::optional<Compiler::VariableRef> Compiler::resolve_variable(std::string_view name) {
    const std::optional<LocalRef> local = find_local(*active_context, name);
    if (local.has_value()) {
        return VariableRef{VariableKind::Local, local->index};
    }
    if (active_context->is_function) {
        const int upvalue = resolve_upvalue(*active_context, name);
        if (upvalue >= 0) {
            return VariableRef{VariableKind::Upvalue, upvalue};
        }
    }
    if (vm.find_global(std::string(name)) != nullptr) {
        return VariableRef{VariableKind::Global, add_global_name(name)};
    }
    return std::nullopt;
}

int Compiler::compile_expr(const Expr& expression) {
    switch (expression.type) {
        case ExprType::Literal:
            return compile_literal(static_cast<const LiteralExpr&>(expression));
        case ExprType::Identifier:
            return compile_identifier(static_cast<const IdentifierExpr&>(expression).name);
        case ExprType::Varargs:
            return compile_varargs();
        case ExprType::New:
            return compile_new(static_cast<const NewExpr&>(expression));
        case ExprType::Function:
            return compile_function_expression(static_cast<const FunctionExpr&>(expression));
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

int Compiler::compile_literal(const LiteralExpr& expression) {
    Value value = Value::null();
    if (std::holds_alternative<bool>(expression.value)) {
        value = Value(std::get<bool>(expression.value));
    } else if (std::holds_alternative<std::int64_t>(expression.value)) {
        value = Value(std::get<std::int64_t>(expression.value));
    } else if (std::holds_alternative<double>(expression.value)) {
        value = Value(std::get<double>(expression.value));
    } else if (std::holds_alternative<std::string>(expression.value)) {
        value = vm.make_string(std::get<std::string>(expression.value));
    }
    const int destination = allocate_register();
    emit(iLoadConst(destination, add_constant(value)));
    return destination;
}

int Compiler::compile_identifier(std::string_view name) {
    const std::optional<VariableRef> variable = resolve_variable(name);
    if (!variable) {
        throw CompileError("undefined variable '" + std::string(name) + "'");
    }
    if (variable->kind == VariableKind::Local)
        return variable->index;
    const int destination = allocate_register();
    if (variable->kind == VariableKind::Upvalue) {
        emit(iGetUpvalue(destination, variable->index));
    } else {
        emit(iGetGlobal(destination, variable->index));
    }
    return destination;
}

int Compiler::compile_varargs() {
    if (!active_context->variadic) {
        throw CompileError("'...' can only be used inside a variadic function");
    }
    const int destination = allocate_register();
    emit(iGetVararg(destination, 0));
    return destination;
}

int Compiler::compile_new(const NewExpr& expression) {
    const int class_value = compile_identifier(expression.class_variable);
    const int destination = allocate_register();
    emit(iNewObject(destination, class_value));
    return destination;
}

int Compiler::compile_unary(const UnaryExpr& expression) {
    const int operand = compile_expr(*expression.operand);
    const int destination = allocate_register();
    if (expression.op == "+")
        emit(iPos(destination, operand));
    else if (expression.op == "-")
        emit(iNeg(destination, operand));
    else if (expression.op == "~")
        emit(iBitNot(destination, operand));
    else if (expression.op == "!")
        emit(iNot(destination, operand));
    else
        throw CompileError("unsupported unary operator '" + expression.op + "'");
    return destination;
}

int Compiler::compile_binary(const BinaryExpr& expression) {
    if (expression.op == "and" || expression.op == "or") {
        return compile_logical(expression);
    }
    const int left = compile_expr(*expression.left);
    const int right = compile_expr(*expression.right);
    const int destination = allocate_register();
    const std::string& op = expression.op;
    if (op == "+")
        emit(iAdd(destination, left, right));
    else if (op == "-")
        emit(iSub(destination, left, right));
    else if (op == "*")
        emit(iMul(destination, left, right));
    else if (op == "/")
        emit(iDiv(destination, left, right));
    else if (op == "//")
        emit(iIDiv(destination, left, right));
    else if (op == "%")
        emit(iMod(destination, left, right));
    else if (op == "&")
        emit(iBitAnd(destination, left, right));
    else if (op == "|")
        emit(iBitOr(destination, left, right));
    else if (op == "~")
        emit(iBitXor(destination, left, right));
    else if (op == "<<")
        emit(iShl(destination, left, right));
    else if (op == ">>")
        emit(iShr(destination, left, right));
    else if (op == "..")
        emit(iConcat(destination, left, right));
    else if (op == "==")
        emit(iEq(destination, left, right));
    else if (op == "!=")
        emit(iNe(destination, left, right));
    else if (op == "<")
        emit(iLt(destination, left, right));
    else if (op == "<=")
        emit(iLe(destination, left, right));
    else if (op == ">")
        emit(iGt(destination, left, right));
    else if (op == ">=")
        emit(iGe(destination, left, right));
    else
        throw CompileError("unsupported binary operator '" + op + "'");
    return destination;
}

int Compiler::compile_logical(const BinaryExpr& expression) {
    const int left = compile_expr(*expression.left);
    const int destination = allocate_register();
    emit(iToBool(destination, left));
    const Op jump_op = expression.op == "and" ? Op::JumpIfFalse : Op::JumpIfTrue;
    const std::size_t jump = emit(makeABx(jump_op, destination, 0));
    const int right = compile_expr(*expression.right);
    emit(iToBool(destination, right));
    patch_jump(jump, jump_op, destination, vm.code.size());
    return destination;
}

int Compiler::compile_member(const MemberExpr& expression) {
    const int receiver = compile_expr(*expression.object);
    const int destination = allocate_register();
    const int site = add_member_site(expression.name, 0);
    emit(iGetMember(destination, receiver, site));
    return destination;
}

int Compiler::compile_member_call(const MemberExpr& member,
    const std::vector<std::unique_ptr<Expr>>& argument_expressions, std::size_t result_count) {
    const bool expands_varargs =
        !argument_expressions.empty() && argument_expressions.back()->type == ExprType::Varargs;
    const std::size_t fixed_count = argument_expressions.size() - (expands_varargs ? 1 : 0);
    if (fixed_count > MASK_C) {
        throw CompileError("too many member arguments");
    }
    if (expands_varargs && !active_context->variadic) {
        throw CompileError("'...' can only be used inside a variadic function");
    }

    const int receiver = compile_expr(*member.object);
    std::vector<int> arguments;
    arguments.reserve(fixed_count);
    for (std::size_t i = 0; i < fixed_count; ++i) {
        arguments.push_back(compile_expr(*argument_expressions[i]));
    }

    // base 同时保存 receiver 和返回值；调用处写出的参数从 base+1 开始。
    // 方法的第一个显式形参直接映射到 base，无需在运行时移动参数。
    const std::size_t span = std::max<std::size_t>(1 + arguments.size(), std::max<std::size_t>(1, result_count));
    const int base = allocate_register();
    for (std::size_t i = 1; i < span; ++i)
        allocate_register();
    emit(iMove(base, receiver));
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        emit(iMove(base + 1 + static_cast<int>(i), arguments[i]));
    }
    const int site = add_member_site(member.name, arguments.size());
    emit(expands_varargs ? iCallMemberVararg(base, base, site) : iCallMember(base, base, site));
    emit(iAdjustResults(base, static_cast<int>(result_count)));
    return base;
}

int Compiler::compile_call(const CallExpr& expression, std::size_t result_count) {
    const bool expands_varargs =
        !expression.arguments.empty() && expression.arguments.back()->type == ExprType::Varargs;
    const std::size_t fixed_count = expression.arguments.size() - (expands_varargs ? 1 : 0);
    if (fixed_count > MASK_C) {
        throw CompileError("too many function arguments");
    }
    if (expands_varargs && !active_context->variadic) {
        throw CompileError("'...' can only be used inside a variadic function");
    }
    if (expression.callee->type == ExprType::Member) {
        return compile_member_call(static_cast<const MemberExpr&>(*expression.callee), expression.arguments,
            result_count);
    }
    const int function = compile_expr(*expression.callee);
    std::vector<int> arguments;
    arguments.reserve(fixed_count);
    for (std::size_t i = 0; i < fixed_count; ++i) {
        arguments.push_back(compile_expr(*expression.arguments[i]));
    }
    const std::size_t span = std::max<std::size_t>(arguments.size(), std::max<std::size_t>(1, result_count));
    const int base = allocate_register();
    for (std::size_t i = 1; i < span; ++i)
        allocate_register();
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        emit(iMove(base + static_cast<int>(i), arguments[i]));
    }
    emit(expands_varargs ? iCallValueVararg(base, function, static_cast<int>(arguments.size()))
                         : iCallValue(base, function, static_cast<int>(arguments.size())));
    emit(iAdjustResults(base, static_cast<int>(result_count)));
    return base;
}

std::vector<int> Compiler::compile_value_list(const std::vector<std::unique_ptr<Expr>>& expressions,
    std::size_t requested_count) {
    std::vector<int> values;
    values.reserve(requested_count);

    for (std::size_t i = 0; i < expressions.size(); ++i) {
        const Expr& expression = *expressions[i];
        const bool expanding_call = i + 1 == expressions.size() && expression.type == ExprType::Call;
        const bool expanding_varargs = i + 1 == expressions.size() && expression.type == ExprType::Varargs;
        const std::size_t remaining = requested_count > values.size() ? requested_count - values.size() : 0;
        const std::size_t produced = expanding_call || expanding_varargs ? remaining : 1;
        int first = 0;
        if (expanding_call) {
            first = compile_call(static_cast<const CallExpr&>(expression), produced);
        } else if (expanding_varargs) {
            if (!active_context->variadic) {
                throw CompileError("'...' can only be used inside a variadic function");
            }
            if (produced != 0) {
                first = allocate_register();
                emit(iGetVararg(first, 0));
                for (std::size_t j = 1; j < produced; ++j) {
                    const int destination = allocate_register();
                    emit(iGetVararg(destination, static_cast<int>(j)));
                }
            }
        } else {
            first = compile_expr(expression);
        }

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

void Compiler::compile_var_decl(const VarDeclStatement& statement) {
    LocalScope& scope = active_context->scopes.back();
    for (std::size_t i = 0; i < statement.names.size(); ++i) {
        const std::string& name = statement.names[i];
        if (scope.locals.find(name) != scope.locals.end()) {
            throw CompileError("variable '" + name + "' is already declared");
        }
        const auto current = statement.names.begin() + static_cast<std::ptrdiff_t>(i);
        if (std::find(statement.names.begin(), current, name) != current) {
            throw CompileError("variable '" + name + "' is already declared");
        }
    }

    std::vector<int> variables;
    variables.reserve(statement.names.size());
    for (const std::string& name : statement.names) {
        const int variable = allocate_register();
        variables.push_back(variable);
        scope.locals.emplace(name, variable);
    }

    const int null_constant = add_constant(Value::null());
    for (const int variable : variables) {
        emit(iLoadConst(variable, null_constant));
    }

    const std::vector<int> values = compile_value_list(statement.values, variables.size());
    for (std::size_t i = 0; i < variables.size(); ++i) {
        emit(iMove(variables[i], values[i]));
    }
}

void Compiler::compile_assignment(const AssignStatement& statement) {
    std::vector<VariableRef> variables;
    variables.reserve(statement.names.size());
    for (const std::string& name : statement.names) {
        const std::optional<VariableRef> variable = resolve_variable(name);
        if (!variable)
            throw CompileError("undefined variable '" + name + "'");
        if (variable->kind == VariableKind::Global) {
            throw CompileError("cannot assign to global '" + name + "'");
        }
        variables.push_back(*variable);
    }

    const std::vector<int> values = compile_value_list(statement.values, variables.size());
    for (std::size_t i = 0; i < variables.size(); ++i) {
        if (variables[i].kind == VariableKind::Local) {
            emit(iMove(variables[i].index, values[i]));
        } else if (variables[i].kind == VariableKind::Upvalue) {
            emit(iSetUpvalue(variables[i].index, values[i]));
        }
    }
}

void Compiler::compile_member_assignment(const MemberAssignStatement& statement) {
    const int receiver = compile_expr(*statement.object);
    const int value = compile_expr(*statement.value);
    const int site = add_member_site(statement.name, 0);
    emit(iSetMember(receiver, value, site));
}

void Compiler::compile_if(const IfStatement& statement) {
    std::vector<std::size_t> exit_jumps;
    for (const IfBranch& branch : statement.branches) {
        const int condition = compile_expr(*branch.condition);
        const int boolean = allocate_register();
        emit(iToBool(boolean, condition));
        const std::size_t next_branch = emit(iJumpIfFalse(boolean, 0));
        compile_scoped_statements(branch.body);
        exit_jumps.push_back(emit(iJump(0)));
        patch_jump(next_branch, Op::JumpIfFalse, boolean, vm.code.size());
    }
    if (statement.else_body)
        compile_scoped_statements(*statement.else_body);
    for (const std::size_t jump : exit_jumps)
        patch_jump(jump, vm.code.size());
}

void Compiler::compile_while(const WhileStatement& statement) {
    const std::size_t condition_start = vm.code.size();
    const int condition = compile_expr(*statement.condition);
    const int boolean = allocate_register();
    emit(iToBool(boolean, condition));
    const std::size_t exit_jump = emit(iJumpIfFalse(boolean, 0));
    active_context->loops.push_back({condition_start, active_context->scopes.size(), {}});
    try {
        compile_scoped_statements(statement.body);
    } catch (...) {
        active_context->loops.pop_back();
        throw;
    }
    const std::size_t continue_jump = emit(iJump(0));
    patch_jump(continue_jump, condition_start);
    const std::size_t loop_end = vm.code.size();
    patch_jump(exit_jump, Op::JumpIfFalse, boolean, loop_end);
    for (const std::size_t jump : active_context->loops.back().break_jumps) {
        patch_jump(jump, loop_end);
    }
    active_context->loops.pop_back();
}

void Compiler::compile_break() {
    if (active_context->loops.empty()) {
        throw CompileError("'break' can only be used inside a while loop");
    }
    const LoopContext& loop = active_context->loops.back();
    emit_close_for_scope_exit(loop.retained_scope_count);
    active_context->loops.back().break_jumps.push_back(emit(iJump(0)));
}

void Compiler::compile_continue() {
    if (active_context->loops.empty()) {
        throw CompileError("'continue' can only be used inside a while loop");
    }
    const LoopContext& loop = active_context->loops.back();
    emit_close_for_scope_exit(loop.retained_scope_count);
    const std::size_t jump = emit(iJump(0));
    patch_jump(jump, loop.continue_target);
}

void Compiler::emit_null_return() { emit(iReturnValues(0, 0)); }

void Compiler::compile_return(const ReturnStatement& statement) {
    if (!active_context->is_function) {
        throw CompileError("'return' can only be used inside a function");
    }
    const bool expands_varargs = !statement.values.empty() && statement.values.back()->type == ExprType::Varargs;
    if (expands_varargs) {
        if (!active_context->variadic) {
            throw CompileError("'...' can only be used inside a variadic function");
        }
        const std::size_t fixed_count = statement.values.size() - 1;
        std::vector<int> fixed_values;
        fixed_values.reserve(fixed_count);
        for (std::size_t i = 0; i < fixed_count; ++i) {
            fixed_values.push_back(compile_expr(*statement.values[i]));
        }
        int result_base = 0;
        if (!fixed_values.empty()) {
            result_base = allocate_register();
            for (std::size_t i = 1; i < fixed_values.size(); ++i)
                allocate_register();
            for (std::size_t i = 0; i < fixed_values.size(); ++i) {
                emit(iMove(result_base + static_cast<int>(i), fixed_values[i]));
            }
        }
        emit(iReturnVarargs(result_base, static_cast<int>(fixed_count)));
        return;
    }

    const std::vector<int> values = compile_value_list(statement.values, statement.values.size());
    if (values.empty()) {
        emit_null_return();
        return;
    }

    const int result_base = allocate_register();
    for (std::size_t i = 1; i < values.size(); ++i)
        allocate_register();
    for (std::size_t i = 0; i < values.size(); ++i) {
        emit(iMove(result_base + static_cast<int>(i), values[i]));
    }
    emit(iReturnValues(result_base, static_cast<int>(values.size())));
}

void Compiler::compile_closure_into(int destination, const std::vector<std::string>& parameters, bool variadic,
    const StatementList& body) {
    const std::size_t prototype_index = compile_function_prototype(parameters, variadic, body);
    emit(iMakeClosure(destination, static_cast<int>(prototype_index)));
}

std::size_t Compiler::compile_function_prototype(const std::vector<std::string>& parameters, bool variadic,
    const StatementList& body) {
    const std::size_t arity = parameters.size();
    if (arity > MASK_C) {
        throw CompileError("too many function parameters");
    }
    if (vm.function_prototypes.size() > MASK_Bx) {
        throw CompileError("too many function prototypes");
    }

    const std::size_t skip_body = emit(iJump(0));
    const std::size_t entry = vm.code.size();
    const std::size_t prototype_index = vm.function_prototypes.size();
    vm.function_prototypes.push_back(FunctionPrototype{static_cast<std::uint64_t>(entry), arity, {}, variadic});
    FunctionContext child(active_context, true);
    child.variadic = variadic;
    FunctionContext* outer = active_context;
    active_context = &child;
    try {
        LocalScope& parameter_scope = active_context->scopes.back();
        for (const std::string& parameter : parameters) {
            if (parameter_scope.locals.find(parameter) != parameter_scope.locals.end()) {
                throw CompileError("duplicate function parameter '" + parameter + "'");
            }
            parameter_scope.locals.emplace(parameter, allocate_register());
        }
        compile_statements(body);
        emit_null_return();
    } catch (...) {
        active_context = outer;
        throw;
    }
    active_context = outer;
    vm.function_prototypes[prototype_index].upvalues = std::move(child.upvalues);
    patch_jump(skip_body, vm.code.size());
    return prototype_index;
}

int Compiler::compile_function_expression(const FunctionExpr& expression) {
    const int destination = allocate_register();
    compile_closure_into(destination, expression.parameters, expression.variadic, expression.body);
    return destination;
}

ClassMethodPrototype Compiler::compile_class_method(const ClassMethod& method) {
    // A method is an ordinary closure.  Its receiver is the first explicit
    // parameter for fixed-arity methods.  Variadic methods receive the
    // receiver as the first value in `...`.
    if (!method.variadic && method.parameters.empty()) {
        throw CompileError("method '" + method.name + "' must declare a receiver parameter");
    }
    return ClassMethodPrototype{
        method.name, compile_function_prototype(method.parameters, method.variadic, method.body)};
}

void Compiler::compile_class_definition(const ClassDefinitionStatement& statement) {
    LocalScope& scope = active_context->scopes.back();
    if (scope.locals.find(statement.name) != scope.locals.end()) {
        throw CompileError("variable '" + statement.name + "' is already declared");
    }
    if (vm.class_prototypes.size() > MASK_Bx) {
        throw CompileError("too many class prototypes");
    }

    std::unordered_map<std::string, bool> member_names;
    for (const ClassMethod& method : statement.methods) {
        if (!member_names.emplace(method.name, true).second) {
            throw CompileError("duplicate class member '" + method.name + "'");
        }
    }

    std::optional<int> base;
    if (statement.base_name.has_value()) {
        base = compile_identifier(*statement.base_name);
    }

    // Class 保存方法 ClosureObject。方法可以捕获类定义处的外层变量；
    // 对象状态通过第一个 receiver 形参上的动态字段访问。
    const int destination = allocate_register();
    ClassPrototype prototype;
    prototype.name = statement.name;
    for (const ClassMethod& method : statement.methods) {
        prototype.methods.push_back(compile_class_method(method));
    }

    const std::size_t prototype_index = vm.class_prototypes.size();
    vm.class_prototypes.push_back(std::move(prototype));
    emit(iMakeClass(destination, static_cast<int>(prototype_index)));
    if (base.has_value()) {
        emit(iSetClassBase(destination, *base));
    }
    scope.locals.emplace(statement.name, destination);
}

} // namespace alang
