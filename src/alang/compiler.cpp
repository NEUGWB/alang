#include "alang/compiler.h"

#include "alang/vm.h"

#include <algorithm>
#include <limits>

namespace alang {

template <typename EmitBody> int Compiler::compile_chunk(std::string_view source_name, EmitBody emit_body) {
    if (active_context != nullptr) {
        throw CompileError("compiler is already compiling a chunk");
    }
    current_line = 1;
    last_source_line = 1;

    CompiledUnitBuilder builder;
    active_unit = &builder;
    vm.compiling_unit = &builder;
    FunctionPrototype& prototype = builder.function_prototypes.front();
    prototype.arity = repl_state == nullptr ? 0 : 1;
    prototype.variadic = true;
    FunctionContext root(nullptr, true, 0);
    root.variadic = true;
    active_context = &root;
    try {
        builder.source_name = vm.make_string_value(source_name);
        if (repl_state != nullptr) {
            const int environment = allocate_local_register();
            root.scopes.front().locals.emplace(std::string(REPL_ENVIRONMENT_LOCAL), environment);
        }
        emit_body();
        emit_null_return();
        finalize_returns();
        close_function_debug_info();
        prototype.stack_size = static_cast<std::size_t>(root.max_register_top);
        CompiledUnit* compiled = vm.pack_compiled_unit(builder);
        auto compiled_root = vm.gc.root(compiled);
        active_context = nullptr;
        active_unit = nullptr;
        vm.compiling_unit = nullptr;
        return vm.push_compiled_closure(compiled, 0);
    } catch (const CompileError& error) {
        active_context = nullptr;
        active_unit = nullptr;
        vm.compiling_unit = nullptr;
        throw CompileError(std::string(source_name) + ":" + std::to_string(last_source_line) + ": " + error.what());
    } catch (...) {
        active_context = nullptr;
        active_unit = nullptr;
        vm.compiling_unit = nullptr;
        throw;
    }
}

namespace {

class SourceLineGuard {
public:
    SourceLineGuard(std::size_t& current, std::size_t line) : current(current), previous(current) { current = line; }
    ~SourceLineGuard() { current = previous; }

private:
    std::size_t& current;
    std::size_t previous;
};

std::optional<int> immediate_integer(const Expr& expression) {
    if (expression.type != ExprType::Literal)
        return std::nullopt;
    const auto& literal = static_cast<const LiteralExpr&>(expression);
    if (!std::holds_alternative<std::int64_t>(literal.value))
        return std::nullopt;
    const std::int64_t value = std::get<std::int64_t>(literal.value);
    if (value < 0 || value > MASK_C)
        return std::nullopt;
    return static_cast<int>(value);
}

std::optional<Op> binary_opcode(std::string_view op) {
    if (op == "+") return Op::Add;
    if (op == "-") return Op::Sub;
    if (op == "*") return Op::Mul;
    if (op == "/") return Op::Div;
    if (op == "//") return Op::IDiv;
    if (op == "%") return Op::Mod;
    if (op == "&") return Op::BitAnd;
    if (op == "|") return Op::BitOr;
    if (op == "~") return Op::BitXor;
    if (op == "<<") return Op::Shl;
    if (op == ">>") return Op::Shr;
    if (op == "==") return Op::Eq;
    if (op == "!=") return Op::Ne;
    if (op == "<") return Op::Lt;
    if (op == "<=") return Op::Le;
    if (op == ">") return Op::Gt;
    if (op == ">=") return Op::Ge;
    return std::nullopt;
}

std::optional<int> comparison_index(std::string_view op) {
    const std::optional<Op> operation = binary_opcode(op);
    if (!operation || *operation < Op::Eq || *operation > Op::Ge)
        return std::nullopt;
    return static_cast<int>(*operation) - static_cast<int>(Op::Eq);
}

template <typename T> void append_constant_key(std::string& key, const T& value) {
    key.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

std::string constant_key(const Value& value) {
    std::string key;
    if (value.is_string()) {
        const std::string_view string = value.as_string_view();
        key.reserve(1 + string.size());
        key.push_back(static_cast<char>(ValueType::String));
        if (!string.empty()) {
            key.append(string.data(), string.size());
        }
        return key;
    }
    key.reserve(1 + sizeof(std::uint64_t));
    key.push_back(static_cast<char>(value.type));
    switch (value.type) {
        case ValueType::Null:
            break;
        case ValueType::Bool: {
            const bool payload = value.as_bool();
            append_constant_key(key, payload);
            break;
        }
        case ValueType::Int: {
            const std::int64_t payload = value.as_int();
            append_constant_key(key, payload);
            break;
        }
        case ValueType::Float: {
            const double payload = value.as_float();
            append_constant_key(key, payload);
            break;
        }
        case ValueType::Function:
        case ValueType::CFunction:
        case ValueType::String:
        case ValueType::Class:
        case ValueType::Object:
        case ValueType::PlainObject:
        case ValueType::GCObject: {
            const Object* payload = value.as_object();
            append_constant_key(key, payload);
            break;
        }
        case ValueType::ShortString:
            break;
    }
    return key;
}

bool may_change_variables(const Expr& expression) {
    switch (expression.type) {
        case ExprType::Unary:
            return may_change_variables(*static_cast<const UnaryExpr&>(expression).operand);
        case ExprType::Binary: {
            const BinaryExpr& binary = static_cast<const BinaryExpr&>(expression);
            return may_change_variables(*binary.left) || may_change_variables(*binary.right);
        }
        case ExprType::Conditional: {
            const auto& conditional = static_cast<const ConditionalExpr&>(expression);
            return may_change_variables(*conditional.condition) || may_change_variables(*conditional.true_branch) ||
                may_change_variables(*conditional.false_branch);
        }
        case ExprType::Member:
        case ExprType::Index:
        case ExprType::Call:
        case ExprType::Object:
        case ExprType::Array:
            return true;
        case ExprType::Literal:
        case ExprType::Identifier:
        case ExprType::Varargs:
        case ExprType::New:
        case ExprType::Function:
            return false;
    }
    return true;
}

} // namespace

int Compiler::compile(const StatementList& statements, std::string_view source_name) {
    return compile_chunk(source_name, [&] { compile_statements(statements); });
}

int Compiler::compile(const Statement& statement, std::string_view source_name) {
    return compile_chunk(source_name, [&] { compile_statement(statement); });
}

int Compiler::compile(const Expr& expression, std::string_view source_name) {
    return compile_chunk(source_name, [&] {
        const int result = compile_expr(expression);
        emit_return(iReturnValue(result));
    });
}

int Compiler::compile_repl(const StatementList& statements, ReplState& state, std::string_view source_name) {
    if (repl_state != nullptr) {
        throw CompileError("compiler is already compiling REPL input");
    }
    repl_state = &state;
    pending_repl_variables.clear();
    new_repl_variables.clear();
    try {
        const int result = compile(statements, source_name);
        for (const std::string& name : new_repl_variables) {
            state.variables.insert(name);
        }
        repl_state = nullptr;
        pending_repl_variables.clear();
        return result;
    } catch (...) {
        repl_state = nullptr;
        pending_repl_variables.clear();
        new_repl_variables.clear();
        throw;
    }
}

int Compiler::compile_repl(const Expr& expression, ReplState& state, std::string_view source_name) {
    if (repl_state != nullptr) {
        throw CompileError("compiler is already compiling REPL input");
    }
    repl_state = &state;
    pending_repl_variables.clear();
    new_repl_variables.clear();
    try {
        const int result = compile_chunk(source_name, [&] {
            if (expression.type == ExprType::Call) {
                const int value = compile_call(static_cast<const CallExpr&>(expression), 1, false);
                const std::size_t no_results = emit_test_jump(Op::TestNoResults, value);
                emit(iAdjustResults(value, 1));
                emit_return(iReturnValue(value));
                patch_jump(no_results, active_code().size());
                return;
            }
            const int value = compile_expr(expression);
            emit_return(iReturnValue(value));
        });
        repl_state = nullptr;
        pending_repl_variables.clear();
        return result;
    } catch (...) {
        repl_state = nullptr;
        pending_repl_variables.clear();
        new_repl_variables.clear();
        throw;
    }
}

FunctionPrototype& Compiler::active_prototype() { return active_unit->function_prototypes[active_context->function]; }

const FunctionPrototype& Compiler::active_prototype() const {
    return active_unit->function_prototypes[active_context->function];
}

std::vector<Instruction>& Compiler::active_code() { return active_prototype().code; }

void Compiler::compile_statement(const Statement& statement) {
    last_source_line = statement.line;
    const SourceLineGuard source_line(current_line, statement.line);
    switch (statement.type) {
        case StatementType::VarDecl:
            compile_var_decl(static_cast<const VarDeclStatement&>(statement));
            break;
        case StatementType::Assign:
            compile_assignment(static_cast<const AssignStatement&>(statement));
            break;
        case StatementType::CompoundAssign:
            compile_compound_assignment(static_cast<const CompoundAssignStatement&>(statement));
            break;
        case StatementType::MemberAssign:
            compile_member_assignment(static_cast<const MemberAssignStatement&>(statement));
            break;
        case StatementType::IndexAssign:
            compile_index_assignment(static_cast<const IndexAssignStatement&>(statement));
            break;
        case StatementType::Block:
            compile_scoped_statements(static_cast<const BlockStatement&>(statement).body);
            break;
        case StatementType::If:
            compile_if(static_cast<const IfStatement&>(statement));
            break;
        case StatementType::While:
            compile_while(static_cast<const WhileStatement&>(statement));
            break;
        case StatementType::For:
            compile_for(static_cast<const ForStatement&>(statement));
            break;
        case StatementType::Break:
            compile_break();
            break;
        case StatementType::Continue:
            compile_continue();
            break;
        case StatementType::ClassDefinition:
            compile_class_definition(static_cast<const ClassDefinitionStatement&>(statement));
            break;
        case StatementType::Return:
            compile_return(static_cast<const ReturnStatement&>(statement));
            break;
        case StatementType::Yield:
            compile_yield(static_cast<const YieldStatement&>(statement));
            break;
        case StatementType::Expression:
            if (const Expr& expression = *static_cast<const ExpressionStatement&>(statement).expression;
                expression.type == ExprType::Call) {
                (void)compile_call(static_cast<const CallExpr&>(expression), 0);
            } else {
                (void)compile_expr(expression);
            }
            break;
        default:
            throw CompileError("unknown statement type");
    }
    release_temporaries();
}

void Compiler::compile_statements(const StatementList& statements) {
    for (const std::unique_ptr<Statement>& statement : statements) {
        compile_statement(*statement);
    }
}

int Compiler::allocate_register() { return allocate_registers(1); }

int Compiler::allocate_registers(std::size_t count) {
    const int capacity = static_cast<int>(MASK_A) + 1;
    if (count > static_cast<std::size_t>(capacity) ||
        active_context->next_register > capacity - static_cast<int>(count)) {
        throw CompileError("too many VM local registers");
    }
    const int first = active_context->next_register;
    active_context->next_register += static_cast<int>(count);
    active_context->max_register_top = std::max(active_context->max_register_top, active_context->next_register);
    return first;
}

int Compiler::allocate_local_register() {
    if (active_context->next_register != active_context->local_register_top) {
        throw CompileError("internal compiler error: local allocated while temporaries are active");
    }
    const int result = allocate_register();
    active_context->local_register_top = active_context->next_register;
    return result;
}

void Compiler::restore_register_top(int top) {
    if (top < active_context->local_register_top || top > active_context->next_register) {
        throw CompileError("internal compiler error: invalid register checkpoint");
    }
    active_context->next_register = top;
}

void Compiler::release_temporaries() { active_context->next_register = active_context->local_register_top; }

int Compiler::add_constant(Value value) {
    std::string key = constant_key(value);
    const auto existing = active_context->constants.find(key);
    if (existing != active_context->constants.end()) {
        return existing->second;
    }
    std::vector<Value>& constants = active_prototype().constants;
    if (constants.size() > MASK_Bx) {
        throw CompileError("too many constants");
    }
    constants.push_back(value);
    const int index = static_cast<int>(constants.size() - 1);
    active_context->constants.emplace(std::move(key), index);
    return index;
}

int Compiler::add_string_constant(std::string_view value) {
    std::string key;
    key.reserve(1 + value.size());
    key.push_back(static_cast<char>(ValueType::String));
    if (!value.empty()) {
        key.append(value.data(), value.size());
    }
    const auto existing = active_context->constants.find(key);
    if (existing != active_context->constants.end()) {
        return existing->second;
    }
    std::vector<Value>& constants = active_prototype().constants;
    if (constants.size() > MASK_Bx) {
        throw CompileError("too many constants");
    }
    constants.push_back(vm.make_string(value));
    const int index = static_cast<int>(constants.size() - 1);
    active_context->constants.emplace(std::move(key), index);
    return index;
}

std::size_t Compiler::emit(Instruction instruction) {
    active_code().push_back(instruction);
    if (include_debug_info) {
        active_prototype().lines.push_back(static_cast<std::uint32_t>(current_line));
    }
    return active_code().size() - 1;
}

void Compiler::record_local_debug_info(std::string_view name, int slot) {
    if (!include_debug_info) {
        return;
    }
    const std::size_t scope_depth = active_context->scopes.size() - 1;
    if (scope_depth > std::numeric_limits<std::uint32_t>::max()) {
        throw CompileError("scope nesting is too deep for debug metadata");
    }

    FunctionPrototype& prototype = active_prototype();
    const std::size_t index = prototype.locals.size();
    prototype.locals.push_back({vm.make_string_value(name), static_cast<std::uint32_t>(slot),
        static_cast<std::uint32_t>(active_code().size()), std::numeric_limits<std::uint32_t>::max(),
        static_cast<std::uint32_t>(scope_depth)});
    active_context->scopes.back().debug_locals.push_back(index);
}

void Compiler::close_scope_debug_info(LocalScope& scope) {
    const std::uint32_t end_pc = static_cast<std::uint32_t>(active_code().size());
    std::vector<LocalDebugInfo>& locals = active_prototype().locals;
    for (const std::size_t index : scope.debug_locals) {
        locals[index].end_pc = end_pc;
    }
    scope.debug_locals.clear();
}

void Compiler::close_function_debug_info() {
    for (LocalScope& scope : active_context->scopes) {
        close_scope_debug_info(scope);
    }
}

void Compiler::begin_scope() {
    release_temporaries();
    const std::size_t capture_state = active_context->captured_registers.size();
    active_context->captured_registers.push_back(std::nullopt);
    active_context->scopes.push_back({{}, {}, capture_state, active_context->local_register_top});
}

void Compiler::end_scope() {
    LocalScope& scope = active_context->scopes.back();
    close_scope_debug_info(scope);
    const std::optional<int> captured = active_context->captured_registers[scope.capture_state];
    if (captured.has_value()) {
        emit(iCloseUpvalues(*captured));
    }
    const int register_base = scope.register_base;
    active_context->scopes.pop_back();
    active_context->local_register_top = register_base;
    active_context->next_register = register_base;
}

void Compiler::compile_scoped_statements(const StatementList& statements) {
    begin_scope();
    try {
        compile_statements(statements);
        end_scope();
    } catch (...) {
        const int register_base = active_context->scopes.back().register_base;
        active_context->scopes.pop_back();
        active_context->local_register_top = register_base;
        active_context->next_register = register_base;
        throw;
    }
}

void Compiler::emit_close_for_scope_exit(std::size_t retained_scope_count) {
    if (retained_scope_count >= active_context->scopes.size())
        return;
    std::optional<int> first_captured_register;
    for (std::size_t i = retained_scope_count; i < active_context->scopes.size(); ++i) {
        const std::optional<int> captured = active_context->captured_registers[active_context->scopes[i].capture_state];
        if (captured.has_value() && (!first_captured_register.has_value() || *captured < *first_captured_register)) {
            first_captured_register = captured;
        }
    }
    if (first_captured_register.has_value()) {
        emit(iCloseUpvalues(*first_captured_register));
    }
}

std::optional<int> Compiler::first_captured_register(const std::vector<std::size_t>& capture_states) const {
    std::optional<int> first;
    for (const std::size_t capture_state : capture_states) {
        const std::optional<int> captured = active_context->captured_registers[capture_state];
        if (captured.has_value() && (!first.has_value() || *captured < *first)) {
            first = captured;
        }
    }
    return first;
}

void Compiler::emit_return(Instruction instruction) {
    std::vector<std::size_t> capture_states;
    capture_states.reserve(active_context->scopes.size());
    for (const LocalScope& scope : active_context->scopes) {
        capture_states.push_back(scope.capture_state);
    }

    const std::optional<int> captured = first_captured_register(capture_states);
    std::optional<std::size_t> close_position;
    if (captured.has_value()) {
        close_position = emit(iCloseUpvalues(*captured));
    }

    const std::size_t position = emit(instruction);
    active_context->returns.push_back({position, instruction, std::move(capture_states), close_position});
}

void Compiler::finalize_returns() {
    std::unordered_map<std::uint64_t, std::size_t> exits;
    for (const PendingReturn& pending : active_context->returns) {
        const std::optional<int> captured = first_captured_register(pending.capture_states);
        if (!captured.has_value()) {
            continue;
        }
        if (pending.close_position.has_value()) {
            active_code()[*pending.close_position] = iCloseUpvalues(*captured);
            continue;
        }
        const std::uint64_t key = (static_cast<std::uint64_t>(*captured) << 32) | pending.instruction;
        const auto existing = exits.find(key);
        if (existing != exits.end()) {
            patch_jump(pending.position, existing->second);
            continue;
        }
        const std::size_t trampoline = active_code().size();
        exits.emplace(key, trampoline);
        patch_jump(pending.position, trampoline);
        emit(iCloseUpvalues(*captured));
        emit(pending.instruction);
    }
    active_context->returns.clear();
}

std::size_t Compiler::emit_test_jump(Op test, int source) {
    if (test != Op::TestFalse && test != Op::TestTrue && test != Op::TestNotNull &&
        test != Op::TestNoResults) {
        throw CompileError("invalid test opcode");
    }
    emit(makeABC(test, source, 0, 0));
    return emit(iJump(0));
}

std::vector<std::size_t> Compiler::emit_condition_jumps(const Expr& expression, bool jump_on_true) {
    last_source_line = expression.line;
    const SourceLineGuard source_line(current_line, expression.line);
    if (expression.type == ExprType::Binary) {
        const auto& binary = static_cast<const BinaryExpr&>(expression);
        if (binary.op == "and" || binary.op == "or") {
            const bool collect_both = (binary.op == "and") != jump_on_true;
            const int condition_top = active_context->next_register;
            std::vector<std::size_t> left = emit_condition_jumps(*binary.left,
                collect_both ? jump_on_true : !jump_on_true);
            restore_register_top(condition_top);
            std::vector<std::size_t> right = emit_condition_jumps(*binary.right, jump_on_true);
            if (collect_both) {
                left.insert(left.end(), right.begin(), right.end());
                return left;
            }
            for (const std::size_t jump : left)
                patch_jump(jump, active_code().size());
            return right;
        }
        if (const std::optional<int> comparison = comparison_index(binary.op)) {
            const int base = active_context->next_register;
            int left = compile_expr(*binary.left);
            const std::optional<int> immediate = immediate_integer(*binary.right);
            if (!immediate && left < base && may_change_variables(*binary.right)) {
                const int snapshot = allocate_register();
                emit(iMove(snapshot, left));
                left = snapshot;
            }
            const int right = immediate ? *immediate : compile_expr(*binary.right);
            Instruction test = iTestCompare(*comparison, left, right, jump_on_true);
            if (immediate)
                test = withImmediateC(test);
            emit(test);
            return {emit(iJump(0))};
        }
    }
    const int condition = compile_expr(expression);
    return {emit_test_jump(jump_on_true ? Op::TestTrue : Op::TestFalse, condition)};
}

void Compiler::patch_jump(std::size_t position, std::size_t target) {
    if (target > MASK_Ax)
        throw CompileError("jump target is too large");
    active_code()[position] = iJump(static_cast<int>(target));
}

int Compiler::add_upvalue(FunctionContext& context, bool from_local, int index, std::string_view name) {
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
    context.upvalues.push_back({from_local, static_cast<std::uint16_t>(index), {}});
    if (include_debug_info) {
        context.upvalue_names.emplace_back(name);
    }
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
        std::optional<int>& captured = context.parent->captured_registers[scope.capture_state];
        if (!captured.has_value() || parent_local->index < *captured) {
            captured = parent_local->index;
        }
        return add_upvalue(context, true, parent_local->index, name);
    }
    const int parent_upvalue = resolve_upvalue(*context.parent, name);
    return parent_upvalue < 0 ? -1 : add_upvalue(context, false, parent_upvalue, name);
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
    if (is_repl_variable(name)) {
        return VariableRef{VariableKind::Repl, add_string_constant(name)};
    }
    if (vm.find_global(name) != nullptr) {
        return VariableRef{VariableKind::Global, add_string_constant(name)};
    }
    return std::nullopt;
}

bool Compiler::is_repl_root_scope() const noexcept {
    return repl_state != nullptr && active_context != nullptr && active_context->parent == nullptr &&
           active_context->scopes.size() == 1;
}

bool Compiler::is_repl_variable(std::string_view name) const {
    if (repl_state == nullptr) {
        return false;
    }
    const std::string key(name);
    return pending_repl_variables.find(key) != pending_repl_variables.end() ||
           repl_state->variables.find(key) != repl_state->variables.end();
}

void Compiler::declare_repl_variable(std::string_view name) {
    const std::string key(name);
    if (is_repl_variable(key)) {
        throw CompileError("variable '" + key + "' is already declared");
    }
    pending_repl_variables.insert(key);
    new_repl_variables.push_back(key);
}

int Compiler::compile_repl_environment(int destination) {
    const int result = destination >= 0 ? destination : allocate_register();
    const std::optional<LocalRef> local = find_local(*active_context, REPL_ENVIRONMENT_LOCAL);
    if (local.has_value()) {
        if (result != local->index) {
            emit(iMove(result, local->index));
        }
        return result;
    }
    const int upvalue = resolve_upvalue(*active_context, REPL_ENVIRONMENT_LOCAL);
    if (upvalue < 0) {
        throw CompileError("internal compiler error: missing REPL environment");
    }
    emit(iGetUpvalue(result, upvalue));
    return result;
}

void Compiler::set_repl_variable(std::string_view name, int source) {
    const int environment = compile_repl_environment();
    const int key = allocate_register();
    emit(iLoadConst(key, add_string_constant(name)));
    emit(iSetMember(environment, source, key));
}

int Compiler::compile_expr(const Expr& expression) {
    const int result_base = active_context->next_register;
    const int result = compile_expr_raw(expression);
    if (result < result_base) {
        restore_register_top(result_base);
        return result;
    }
    if (result != result_base) {
        emit(iMove(result_base, result));
    }
    restore_register_top(result_base + 1);
    return result_base;
}

void Compiler::compile_expr_into(const Expr& expression, int destination) {
    const int temporary_top = active_context->next_register;
    const int result = compile_expr_raw(expression, destination);
    if (result != destination) {
        emit(iMove(destination, result));
    }
    restore_register_top(temporary_top);
}

int Compiler::compile_expr_raw(const Expr& expression, int destination) {
    last_source_line = expression.line;
    const SourceLineGuard source_line(current_line, expression.line);
    switch (expression.type) {
        case ExprType::Literal:
            return compile_literal(static_cast<const LiteralExpr&>(expression), destination);
        case ExprType::Identifier:
            return compile_identifier(static_cast<const IdentifierExpr&>(expression).name, destination);
        case ExprType::Varargs:
            return compile_varargs(destination);
        case ExprType::New:
            return compile_new(static_cast<const NewExpr&>(expression), destination);
        case ExprType::Object:
            return compile_object(static_cast<const ObjectExpr&>(expression), destination);
        case ExprType::Array:
            return compile_array(static_cast<const ArrayExpr&>(expression), destination);
        case ExprType::Function:
            return compile_function_expression(static_cast<const FunctionExpr&>(expression), destination);
        case ExprType::Unary:
            return compile_unary(static_cast<const UnaryExpr&>(expression), destination);
        case ExprType::Binary:
            return compile_binary(static_cast<const BinaryExpr&>(expression), destination);
        case ExprType::Conditional:
            return compile_conditional(static_cast<const ConditionalExpr&>(expression), destination);
        case ExprType::Member:
            return compile_member(static_cast<const MemberExpr&>(expression), destination);
        case ExprType::Index:
            return compile_index(static_cast<const IndexExpr&>(expression), destination);
        case ExprType::Call:
            return compile_call(static_cast<const CallExpr&>(expression));
    }
    throw CompileError("unknown expression type");
}

int Compiler::compile_literal(const LiteralExpr& expression, int destination) {
    const int result = destination >= 0 ? destination : allocate_register();
    if (std::holds_alternative<std::int64_t>(expression.value)) {
        const std::int64_t integer = std::get<std::int64_t>(expression.value);
        if (integer >= 0 && integer <= MASK_Bx) {
            emit(iLoadInt(result, static_cast<int>(integer)));
            return result;
        }
    }

    Value value = Value::null();
    int constant = -1;
    if (std::holds_alternative<bool>(expression.value)) {
        value = Value(std::get<bool>(expression.value));
    } else if (std::holds_alternative<std::int64_t>(expression.value)) {
        value = Value(std::get<std::int64_t>(expression.value));
    } else if (std::holds_alternative<double>(expression.value)) {
        value = Value(std::get<double>(expression.value));
    } else if (std::holds_alternative<std::string>(expression.value)) {
        constant = add_string_constant(std::get<std::string>(expression.value));
    }
    if (constant < 0) {
        constant = add_constant(value);
    }
    emit(iLoadConst(result, constant));
    return result;
}

int Compiler::compile_identifier(std::string_view name, int destination) {
    const std::optional<VariableRef> variable = resolve_variable(name);
    if (!variable) {
        throw CompileError("undefined variable '" + std::string(name) + "'");
    }
    if (variable->kind == VariableKind::Local) {
        if (destination >= 0 && destination != variable->index) {
            emit(iMove(destination, variable->index));
            return destination;
        }
        return variable->index;
    }
    const int result = destination >= 0 ? destination : allocate_register();
    switch (variable->kind) {
        case VariableKind::Upvalue:
            emit(iGetUpvalue(result, variable->index));
            break;
        case VariableKind::Repl:
            compile_repl_environment(result);
            emit(iGetMemberConst(result, variable->index));
            break;
        case VariableKind::Global:
            emit(iGetGlobalConst(result, variable->index));
            break;
        case VariableKind::Local:
            break;
    }
    return result;
}

int Compiler::compile_varargs(int destination) {
    if (!active_context->variadic) {
        throw CompileError("'...' can only be used inside a variadic function");
    }
    const int result = destination >= 0 ? destination : allocate_register();
    emit(iGetVararg(result, 0));
    return result;
}

int Compiler::compile_new(const NewExpr& expression, int destination) {
    const int class_value = compile_identifier(expression.class_variable);
    const int result = destination >= 0 ? destination : allocate_register();
    emit(iNewObject(result, class_value));
    return result;
}

int Compiler::compile_object(const ObjectExpr& expression, int destination) {
    // Building the object evaluates child expressions after allocation. Do
    // not overwrite a destination local yet: an initializer such as
    // `value = {.old: value}` must still observe the previous local value.
    const int result = destination >= active_context->local_register_top ? destination : allocate_register();
    emit(iMakePlainObject(result));

    const int field_register_base = active_context->next_register;
    for (const ObjectField& field : expression.fields) {
        const int key = allocate_register();
        compile_expr_into(*field.key, key);
        const int value = allocate_register();
        compile_expr_into(*field.value, value);
        emit(iSetField(result, value, key));
        restore_register_top(field_register_base);
    }
    return result;
}

int Compiler::compile_array(const ArrayExpr& expression, int destination) {
    // Element expressions may still read the old value of a destination local.
    const int result = destination >= active_context->local_register_top ? destination : allocate_register();
    emit(iMakeArray(result));

    const int element_register_base = active_context->next_register;
    for (const auto& element : expression.elements) {
        const int value = allocate_register();
        compile_expr_into(*element, value);
        emit(iArrayAppend(result, value));
        restore_register_top(element_register_base);
    }
    return result;
}

int Compiler::compile_unary(const UnaryExpr& expression, int destination) {
    const int result_base = active_context->next_register;
    const int operand = compile_expr(*expression.operand);
    const int result = destination >= 0 ? destination : operand < result_base ? allocate_register() : operand;
    if (expression.op == "+")
        emit(iPositive(result, operand));
    else if (expression.op == "-")
        emit(iNegative(result, operand));
    else if (expression.op == "~")
        emit(iBitNot(result, operand));
    else if (expression.op == "!")
        emit(iNot(result, operand));
    else
        throw CompileError("unsupported unary operator '" + expression.op + "'");
    return result;
}

int Compiler::compile_binary(const BinaryExpr& expression, int destination) {
    if (expression.op == "and" || expression.op == "or") {
        return compile_logical(expression, destination);
    }
    if (expression.op == "??") {
        const int result = destination >= active_context->local_register_top ? destination : allocate_register();
        compile_expr_into(*expression.left, result);
        const std::size_t short_circuit = emit_test_jump(Op::TestNotNull, result);
        compile_expr_into(*expression.right, result);
        patch_jump(short_circuit, active_code().size());
        return result;
    }
    const int result_base = active_context->next_register;
    int left = compile_expr(*expression.left);
    const std::optional<int> immediate = immediate_integer(*expression.right);
    const std::optional<Op> operation = binary_opcode(expression.op);
    if (immediate && operation) {
        const int result = destination >= 0 ? destination : left >= result_base ? left : allocate_register();
        emit(withImmediateC(makeABC(*operation, result, left, *immediate)));
        return result;
    }
    if (left < result_base && may_change_variables(*expression.right)) {
        const int snapshot = allocate_register();
        emit(iMove(snapshot, left));
        left = snapshot;
    }
    int right = -1;
    if (destination >= active_context->local_register_top && destination != left) {
        compile_expr_into(*expression.right, destination);
        right = destination;
    } else {
        right = compile_expr(*expression.right);
    }
    int result = destination;
    if (result < 0) {
        if (left >= result_base) {
            result = left;
        } else if (right >= result_base) {
            result = right;
        } else {
            result = allocate_register();
        }
    }
    const std::string& op = expression.op;
    if (op == "+")
        emit(iAdd(result, left, right));
    else if (op == "-")
        emit(iSub(result, left, right));
    else if (op == "*")
        emit(iMul(result, left, right));
    else if (op == "/")
        emit(iDiv(result, left, right));
    else if (op == "//")
        emit(iIDiv(result, left, right));
    else if (op == "%")
        emit(iMod(result, left, right));
    else if (op == "&")
        emit(iBitAnd(result, left, right));
    else if (op == "|")
        emit(iBitOr(result, left, right));
    else if (op == "~")
        emit(iBitXor(result, left, right));
    else if (op == "<<")
        emit(iShl(result, left, right));
    else if (op == ">>")
        emit(iShr(result, left, right));
    else if (op == "==")
        emit(iEq(result, left, right));
    else if (op == "!=")
        emit(iNe(result, left, right));
    else if (op == "<")
        emit(iLt(result, left, right));
    else if (op == "<=")
        emit(iLe(result, left, right));
    else if (op == ">")
        emit(iGt(result, left, right));
    else if (op == ">=")
        emit(iGe(result, left, right));
    else if (op == "is")
        emit(iIs(result, left, right));
    else
        throw CompileError("unsupported binary operator '" + op + "'");
    return result;
}

int Compiler::compile_conditional(const ConditionalExpr& expression, int destination) {
    const int result = destination >= active_context->local_register_top ? destination : allocate_register();
    const int branch_top = active_context->next_register;
    const std::vector<std::size_t> false_jumps = emit_condition_jumps(*expression.condition, false);
    restore_register_top(branch_top);
    compile_expr_into(*expression.true_branch, result);
    const std::size_t end_jump = emit(iJump(0));
    for (const std::size_t jump : false_jumps) {
        patch_jump(jump, active_code().size());
    }
    compile_expr_into(*expression.false_branch, result);
    patch_jump(end_jump, active_code().size());
    return result;
}

int Compiler::compile_logical(const BinaryExpr& expression, int destination) {
    int result = destination >= active_context->local_register_top ? destination : -1;
    if (result < 0) {
        result = allocate_register();
    }
    const int operand_top = active_context->next_register;
    const int left = compile_expr(*expression.left);
    const Op test_op = expression.op == "and" ? Op::TestFalse : Op::TestTrue;
    const int short_circuit_constant = add_constant(Value(expression.op == "or"));
    const int evaluated_constant = add_constant(Value(expression.op == "and"));
    emit(iLoadConst(result, short_circuit_constant));
    const std::size_t left_jump = emit_test_jump(test_op, left);
    restore_register_top(operand_top);
    const int right = compile_expr(*expression.right);
    const std::size_t right_jump = emit_test_jump(test_op, right);
    emit(iLoadConst(result, evaluated_constant));
    patch_jump(left_jump, active_code().size());
    patch_jump(right_jump, active_code().size());
    return result;
}

int Compiler::compile_member(const MemberExpr& expression, int destination) {
    const int result = destination >= 0 ? destination : allocate_register();
    compile_expr_into(*expression.object, result);
    emit(iGetMemberConst(result, add_string_constant(expression.name)));
    return result;
}

int Compiler::compile_index(const IndexExpr& expression, int destination) {
    const int operand_base = active_context->next_register;
    int receiver = compile_expr(*expression.object);
    if (receiver < operand_base && may_change_variables(*expression.key)) {
        const int snapshot = allocate_register();
        emit(iMove(snapshot, receiver));
        receiver = snapshot;
    }
    const int key = compile_expr(*expression.key);

    int result = destination;
    if (result < 0) {
        if (receiver >= operand_base) {
            result = receiver;
        } else if (key >= operand_base) {
            result = key;
        } else {
            result = allocate_register();
        }
    }
    emit(iGetMember(result, receiver, key));
    return result;
}

int Compiler::compile_member_call(const MemberExpr& member,
    const std::vector<std::unique_ptr<Expr>>& argument_expressions, std::size_t result_count, bool adjust_results) {
    const bool expands_varargs = !argument_expressions.empty() &&
        argument_expressions.back()->type == ExprType::Varargs && !argument_expressions.back()->parenthesized;
    const bool expands_call = !argument_expressions.empty() &&
        argument_expressions.back()->type == ExprType::Call && !argument_expressions.back()->parenthesized;
    const std::size_t fixed_count = argument_expressions.size() - (expands_varargs || expands_call ? 1 : 0);
    if (fixed_count > MASK_C) {
        throw CompileError("too many member arguments");
    }
    if (expands_varargs && !active_context->variadic) {
        throw CompileError("'...' can only be used inside a variadic function");
    }

    const int result_base = active_context->next_register;
    if (expands_call) {
        allocate_register(); // Result slot precedes the receiver and dynamically sized arguments.
        const int receiver = allocate_register();
        compile_expr_into(*member.object, receiver);
        for (std::size_t i = 0; i < fixed_count; ++i) {
            const int argument = allocate_register();
            compile_expr_into(*argument_expressions[i], argument);
        }
        (void)compile_call(static_cast<const CallExpr&>(*argument_expressions.back()), 0, false);
        emit(iCallMemberResults(result_base, add_string_constant(member.name)));
    } else {
        // base holds the receiver/results; explicit arguments start at base+1.
        const std::size_t span = std::max<std::size_t>(1 + fixed_count, std::max<std::size_t>(1, result_count));
        const int base = allocate_registers(span);
        compile_expr_into(*member.object, base);
        for (std::size_t i = 0; i < fixed_count; ++i) {
            compile_expr_into(*argument_expressions[i], base + 1 + static_cast<int>(i));
        }
        const int name_constant = add_string_constant(member.name);
        if (name_constant <= static_cast<int>(MASK_B)) {
            emit(expands_varargs ? iCallMemberVarargConst(base, name_constant, static_cast<int>(fixed_count))
                                 : iCallMemberConst(base, name_constant, static_cast<int>(fixed_count)));
        } else {
            const int name = allocate_register();
            emit(iLoadConst(name, name_constant));
            emit(expands_varargs ? iCallMemberVararg(base, name, static_cast<int>(fixed_count))
                                 : iCallMember(base, name, static_cast<int>(fixed_count)));
        }
    }
    if (adjust_results) {
        emit(iAdjustResults(result_base, static_cast<int>(result_count)));
    }
    const int result_top = result_base + static_cast<int>(result_count);
    if (active_context->next_register < result_top) {
        allocate_registers(result_top - active_context->next_register);
    }
    restore_register_top(result_top);
    return result_base;
}

int Compiler::compile_call(const CallExpr& expression, std::size_t result_count, bool adjust_results) {
    const bool expands_varargs = !expression.arguments.empty() &&
        expression.arguments.back()->type == ExprType::Varargs && !expression.arguments.back()->parenthesized;
    const bool expands_call = !expression.arguments.empty() &&
        expression.arguments.back()->type == ExprType::Call && !expression.arguments.back()->parenthesized;
    const std::size_t fixed_count = expression.arguments.size() - (expands_varargs || expands_call ? 1 : 0);
    if (fixed_count > MASK_C) {
        throw CompileError("too many function arguments");
    }
    if (expands_varargs && !active_context->variadic) {
        throw CompileError("'...' can only be used inside a variadic function");
    }
    if (expression.callee->type == ExprType::Member) {
        return compile_member_call(static_cast<const MemberExpr&>(*expression.callee), expression.arguments,
            result_count, adjust_results);
    }
    const int result_base = active_context->next_register;
    if (expands_call) {
        const int function = allocate_register();
        compile_expr_into(*expression.callee, function);
        for (std::size_t i = 0; i < fixed_count; ++i) {
            const int argument = allocate_register();
            compile_expr_into(*expression.arguments[i], argument);
        }
        (void)compile_call(static_cast<const CallExpr&>(*expression.arguments.back()), 0, false);
        emit(iCallValueResults(result_base));
    } else {
        const std::size_t span = std::max<std::size_t>(fixed_count, std::max<std::size_t>(1, result_count));
        const int base = allocate_registers(span);

        // Callee is evaluated before arguments and preserved if they can modify its local.
        const int function_base = active_context->next_register;
        int function = compile_expr(*expression.callee);
        const bool arguments_may_change_variables = std::any_of(expression.arguments.begin(),
            expression.arguments.begin() + static_cast<std::ptrdiff_t>(fixed_count),
            [](const std::unique_ptr<Expr>& argument) { return may_change_variables(*argument); });
        if (function < function_base && arguments_may_change_variables) {
            const int snapshot = allocate_register();
            emit(iMove(snapshot, function));
            function = snapshot;
        }

        for (std::size_t i = 0; i < fixed_count; ++i) {
            compile_expr_into(*expression.arguments[i], base + static_cast<int>(i));
        }
        emit(expands_varargs ? iCallValueVararg(base, function, static_cast<int>(fixed_count))
                             : iCallValue(base, function, static_cast<int>(fixed_count)));
    }
    if (adjust_results) {
        emit(iAdjustResults(result_base, static_cast<int>(result_count)));
    }
    const int result_top = result_base + static_cast<int>(result_count);
    if (active_context->next_register < result_top) {
        allocate_registers(result_top - active_context->next_register);
    }
    restore_register_top(result_top);
    return result_base;
}

std::vector<int> Compiler::compile_value_list(const std::vector<std::unique_ptr<Expr>>& expressions,
    std::size_t requested_count) {
    std::vector<int> values;
    values.reserve(requested_count);

    for (std::size_t i = 0; i < expressions.size(); ++i) {
        const Expr& expression = *expressions[i];
        const bool expandable = i + 1 == expressions.size() && !expression.parenthesized;
        const bool expanding_call = expandable && expression.type == ExprType::Call;
        const bool expanding_varargs = expandable && expression.type == ExprType::Varargs;
        const std::size_t remaining = requested_count > values.size() ? requested_count - values.size() : 0;
        const std::size_t produced = expanding_call || expanding_varargs ? remaining : 1;
        if (expanding_call) {
            const int first = compile_call(static_cast<const CallExpr&>(expression), produced);
            for (std::size_t j = 0; j < produced; ++j) {
                values.push_back(first + static_cast<int>(j));
            }
        } else if (expanding_varargs) {
            if (!active_context->variadic) {
                throw CompileError("'...' can only be used inside a variadic function");
            }
            for (std::size_t j = 0; j < produced; ++j) {
                const int destination = allocate_register();
                emit(iGetVararg(destination, static_cast<int>(j)));
                values.push_back(destination);
            }
        } else {
            const int value_base = active_context->next_register;
            if (remaining == 0) {
                if (expression.type == ExprType::Call) {
                    (void)compile_call(static_cast<const CallExpr&>(expression), 0);
                } else {
                    (void)compile_expr(expression);
                }
                restore_register_top(value_base);
                continue;
            }
            if (expression.type == ExprType::Call) {
                values.push_back(compile_expr(expression));
            } else {
                const int destination = allocate_register();
                compile_expr_into(expression, destination);
                values.push_back(destination);
            }
        }
    }

    if (values.size() < requested_count) {
        const int null_constant = add_constant(Value::null());
        while (values.size() < requested_count) {
            const int null_value = allocate_register();
            emit(iLoadConst(null_value, null_constant));
            values.push_back(null_value);
        }
    }
    return values;
}

void Compiler::compile_var_decl(const VarDeclStatement& statement) {
    if (is_repl_root_scope()) {
        for (std::size_t i = 0; i < statement.names.size(); ++i) {
            const std::string& name = statement.names[i];
            const auto current = statement.names.begin() + static_cast<std::ptrdiff_t>(i);
            if (std::find(statement.names.begin(), current, name) != current || is_repl_variable(name)) {
                throw CompileError("variable '" + name + "' is already declared");
            }
        }
        for (const std::string& name : statement.names) {
            declare_repl_variable(name);
        }

        const int null_value = allocate_register();
        emit(iLoadConst(null_value, add_constant(Value::null())));
        for (const std::string& name : statement.names) {
            const int temporary_top = active_context->next_register;
            set_repl_variable(name, null_value);
            restore_register_top(temporary_top);
        }
        release_temporaries();

        if (statement.names.size() == 1 && statement.values.size() == 1 &&
            statement.values.front()->type == ExprType::Function) {
            const int value = allocate_register();
            compile_function_expression(static_cast<const FunctionExpr&>(*statement.values.front()), value,
                statement.names.front());
            const int temporary_top = active_context->next_register;
            set_repl_variable(statement.names.front(), value);
            restore_register_top(temporary_top);
            return;
        }

        const std::vector<int> values = compile_value_list(statement.values, statement.names.size());
        for (std::size_t i = 0; i < statement.names.size(); ++i) {
            const int temporary_top = active_context->next_register;
            set_repl_variable(statement.names[i], values[i]);
            restore_register_top(temporary_top);
        }
        return;
    }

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
        const int variable = allocate_local_register();
        variables.push_back(variable);
        scope.locals.emplace(name, variable);
    }

    const int null_constant = add_constant(Value::null());
    for (const int variable : variables) {
        emit(iLoadConst(variable, null_constant));
    }

    if (variables.size() == 1 && statement.values.size() == 1) {
        if (statement.values.front()->type == ExprType::Function) {
            compile_function_expression(static_cast<const FunctionExpr&>(*statement.values.front()), variables.front(),
                statement.names.front());
            record_local_debug_info(statement.names.front(), variables.front());
            return;
        }
        compile_expr_into(*statement.values.front(), variables.front());
        record_local_debug_info(statement.names.front(), variables.front());
        return;
    }

    const std::vector<int> values = compile_value_list(statement.values, variables.size());
    for (std::size_t i = 0; i < variables.size(); ++i) {
        emit(iMove(variables[i], values[i]));
    }
    for (std::size_t i = 0; i < variables.size(); ++i) {
        record_local_debug_info(statement.names[i], variables[i]);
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

    if (variables.size() == 1 && statement.values.size() == 1 && variables.front().kind == VariableKind::Local) {
        compile_expr_into(*statement.values.front(), variables.front().index);
        return;
    }

    const std::vector<int> values = compile_value_list(statement.values, variables.size());
    for (std::size_t i = 0; i < variables.size(); ++i) {
        if (variables[i].kind == VariableKind::Local) {
            emit(iMove(variables[i].index, values[i]));
        } else if (variables[i].kind == VariableKind::Upvalue) {
            emit(iSetUpvalue(variables[i].index, values[i]));
        } else if (variables[i].kind == VariableKind::Repl) {
            const int temporary_top = active_context->next_register;
            set_repl_variable(statement.names[i], values[i]);
            restore_register_top(temporary_top);
        }
    }
}

void Compiler::compile_compound_assignment(const CompoundAssignStatement& statement) {
    const bool null_coalescing = statement.op == "??";
    const std::optional<Op> operation = null_coalescing ? std::nullopt : binary_opcode(statement.op);
    if (!null_coalescing && !operation) {
        throw CompileError("unsupported compound assignment operator '" + statement.op + "='");
    }

    int receiver = -1;
    int key = -1;
    int current = -1;
    std::optional<VariableRef> variable;
    std::string_view name;

    if (statement.target->type == ExprType::Identifier) {
        name = static_cast<const IdentifierExpr&>(*statement.target).name;
        variable = resolve_variable(name);
        if (!variable) {
            throw CompileError("undefined variable '" + std::string(name) + "'");
        }
        if (variable->kind == VariableKind::Global) {
            throw CompileError("cannot assign to global '" + std::string(name) + "'");
        }
        current = allocate_register();
        compile_identifier(name, current);
    } else if (statement.target->type == ExprType::Member) {
        const auto& member = static_cast<const MemberExpr&>(*statement.target);
        receiver = allocate_register();
        compile_expr_into(*member.object, receiver);
        current = allocate_register();
        emit(iMove(current, receiver));
        emit(iGetMemberConst(current, add_string_constant(member.name)));
        name = member.name;
    } else if (statement.target->type == ExprType::Index) {
        const auto& index = static_cast<const IndexExpr&>(*statement.target);
        receiver = allocate_register();
        compile_expr_into(*index.object, receiver);
        key = allocate_register();
        compile_expr_into(*index.key, key);
        current = allocate_register();
        emit(iGetMember(current, receiver, key));
    } else {
        throw CompileError("invalid compound assignment target");
    }

    std::size_t skip_assignment = 0;
    int result = current;
    if (null_coalescing) {
        skip_assignment = emit_test_jump(Op::TestNotNull, current);
        compile_expr_into(*statement.value, current);
    } else {
        const std::optional<int> immediate = immediate_integer(*statement.value);
        const int right = immediate ? *immediate : compile_expr(*statement.value);
        result = allocate_register();
        Instruction binary = makeABC(*operation, result, current, right);
        if (immediate) {
            binary = withImmediateC(binary);
        }
        emit(binary);
    }

    if (variable) {
        if (variable->kind == VariableKind::Local) {
            emit(iMove(variable->index, result));
        } else if (variable->kind == VariableKind::Upvalue) {
            emit(iSetUpvalue(variable->index, result));
        } else if (variable->kind == VariableKind::Repl) {
            set_repl_variable(name, result);
        }
    } else {
        if (key < 0) {
            key = allocate_register();
            emit(iLoadConst(key, add_string_constant(name)));
        }
        emit(iSetMember(receiver, result, key));
    }
    if (null_coalescing) {
        patch_jump(skip_assignment, active_code().size());
    }
}

void Compiler::compile_member_assignment(const MemberAssignStatement& statement) {
    const int receiver_base = active_context->next_register;
    int receiver = compile_expr(*statement.object);
    if (receiver < receiver_base) {
        const int snapshot = allocate_register();
        emit(iMove(snapshot, receiver));
        receiver = snapshot;
    }
    const int value = compile_expr(*statement.value);
    const int name = allocate_register();
    emit(iLoadConst(name, add_string_constant(statement.name)));
    emit(iSetMember(receiver, value, name));
}

void Compiler::compile_index_assignment(const IndexAssignStatement& statement) {
    const int receiver_base = active_context->next_register;
    int receiver = compile_expr(*statement.object);
    if (receiver < receiver_base) {
        const int snapshot = allocate_register();
        emit(iMove(snapshot, receiver));
        receiver = snapshot;
    }

    const int key_base = active_context->next_register;
    int key = compile_expr(*statement.key);
    if (key < key_base && may_change_variables(*statement.value)) {
        const int snapshot = allocate_register();
        emit(iMove(snapshot, key));
        key = snapshot;
    }

    const int value = compile_expr(*statement.value);
    emit(iSetMember(receiver, value, key));
}

void Compiler::compile_if(const IfStatement& statement) {
    std::vector<std::size_t> exit_jumps;
    for (const IfBranch& branch : statement.branches) {
        const std::vector<std::size_t> next_branch = emit_condition_jumps(*branch.condition, false);
        release_temporaries();
        compile_scoped_statements(branch.body);
        exit_jumps.push_back(emit(iJump(0)));
        for (const std::size_t jump : next_branch)
            patch_jump(jump, active_code().size());
    }
    if (statement.else_body)
        compile_scoped_statements(*statement.else_body);
    for (const std::size_t jump : exit_jumps)
        patch_jump(jump, active_code().size());
}

void Compiler::compile_while(const WhileStatement& statement) {
    const std::size_t condition_start = active_code().size();
    const std::vector<std::size_t> exit_jumps = emit_condition_jumps(*statement.condition, false);
    release_temporaries();
    active_context->loops.push_back({condition_start, active_context->scopes.size(), {}});
    try {
        compile_scoped_statements(statement.body);
    } catch (...) {
        active_context->loops.pop_back();
        throw;
    }
    const std::size_t continue_jump = emit(iJump(0));
    patch_jump(continue_jump, condition_start);
    const std::size_t loop_end = active_code().size();
    for (const std::size_t jump : exit_jumps)
        patch_jump(jump, loop_end);
    for (const std::size_t jump : active_context->loops.back().break_jumps) {
        patch_jump(jump, loop_end);
    }
    active_context->loops.pop_back();
}

void Compiler::compile_for(const ForStatement& statement) {
    const std::size_t enclosing_scope_count = active_context->scopes.size();
    const int register_base = active_context->local_register_top;
    begin_scope();
    bool loop_active = false;
    try {
        for (std::size_t i = 0; i < statement.names.size(); ++i) {
            const std::string& name = statement.names[i];
            if (std::find(statement.names.begin(), statement.names.begin() + static_cast<std::ptrdiff_t>(i), name) !=
                statement.names.begin() + static_cast<std::ptrdiff_t>(i)) {
                throw CompileError("variable '" + name + "' is already declared");
            }
        }

        const int iterator = allocate_local_register();
        compile_expr_into(*statement.iterator, iterator);
        release_temporaries();
        const int callable = allocate_local_register();
        emit(iPrepareIterator(iterator, callable));

        // Iterator state spans the loop, but captured loop variables belong to
        // one iteration. Close them before CallIterator overwrites their slots,
        // including on continue/break; the next iteration gets fresh upvalues.
        const std::size_t retained_scope_count = active_context->scopes.size();
        begin_scope();
        LocalScope& scope = active_context->scopes.back();
        const int variable_base = active_context->local_register_top;
        for (const std::string& name : statement.names) {
            const int variable = allocate_local_register();
            scope.locals.emplace(name, variable);
        }

        const std::size_t call_start = active_code().size();
        emit(iCallIterator(variable_base, iterator, callable));
        const std::size_t exit_jump = emit_test_jump(Op::TestNoResults, variable_base);
        emit(iAdjustResults(variable_base, static_cast<int>(statement.names.size())));
        for (std::size_t i = 0; i < statement.names.size(); ++i) {
            record_local_debug_info(statement.names[i], variable_base + static_cast<int>(i));
        }
        release_temporaries();

        active_context->loops.push_back({call_start, retained_scope_count, {}});
        loop_active = true;
        compile_scoped_statements(statement.body);
        end_scope();
        const std::size_t continue_jump = emit(iJump(0));
        patch_jump(continue_jump, call_start);

        const std::size_t cleanup = active_code().size();
        patch_jump(exit_jump, cleanup);
        for (const std::size_t jump : active_context->loops.back().break_jumps) {
            patch_jump(jump, cleanup);
        }
        active_context->loops.pop_back();
        loop_active = false;
        end_scope();
    } catch (...) {
        if (loop_active) {
            active_context->loops.pop_back();
        }
        active_context->scopes.resize(enclosing_scope_count);
        active_context->local_register_top = register_base;
        active_context->next_register = register_base;
        throw;
    }
}

void Compiler::compile_break() {
    if (active_context->loops.empty()) {
        throw CompileError("'break' can only be used inside a loop");
    }
    const LoopContext& loop = active_context->loops.back();
    emit_close_for_scope_exit(loop.retained_scope_count);
    active_context->loops.back().break_jumps.push_back(emit(iJump(0)));
}

void Compiler::compile_continue() {
    if (active_context->loops.empty()) {
        throw CompileError("'continue' can only be used inside a loop");
    }
    const LoopContext& loop = active_context->loops.back();
    emit_close_for_scope_exit(loop.retained_scope_count);
    const std::size_t jump = emit(iJump(0));
    patch_jump(jump, loop.continue_target);
}

void Compiler::emit_null_return() { emit_return(iReturnValues(0, 0)); }

void Compiler::compile_return(const ReturnStatement& statement) {
    if (!active_context->is_function) {
        throw CompileError("'return' can only be used inside a function");
    }
    const Expr* last = statement.values.empty() ? nullptr : statement.values.back().get();
    const bool expands_varargs = last != nullptr && last->type == ExprType::Varargs && !last->parenthesized;
    const bool expands_call = last != nullptr && last->type == ExprType::Call && !last->parenthesized;
    if (expands_varargs || expands_call) {
        if (expands_varargs && !active_context->variadic) {
            throw CompileError("'...' can only be used inside a variadic function");
        }
        const std::size_t fixed_count = statement.values.size() - 1;
        const int result_base = active_context->next_register;
        for (std::size_t i = 0; i < fixed_count; ++i) {
            const int destination = allocate_register();
            compile_expr_into(*statement.values[i], destination);
        }
        if (expands_varargs) {
            emit_return(iReturnVarargs(fixed_count == 0 ? 0 : result_base, static_cast<int>(fixed_count)));
        } else {
            const int call_base = compile_call(static_cast<const CallExpr&>(*last), 0, false);
            emit_return(iReturnCall(fixed_count == 0 ? call_base : result_base, static_cast<int>(fixed_count)));
        }
        return;
    }

    if (statement.values.size() == 1) {
        emit_return(iReturnValue(compile_expr(*statement.values.front())));
        return;
    }

    const std::vector<int> values = compile_value_list(statement.values, statement.values.size());
    if (values.empty()) {
        emit_null_return();
        return;
    }

    emit_return(iReturnValues(values.front(), static_cast<int>(values.size())));
}

void Compiler::compile_yield(const YieldStatement& statement) {
    const bool expands_varargs = !statement.values.empty() && statement.values.back()->type == ExprType::Varargs;
    if (expands_varargs) {
        if (!active_context->variadic) {
            throw CompileError("'...' can only be used inside a variadic function");
        }
        const std::size_t fixed_count = statement.values.size() - 1;
        std::vector<int> fixed_values;
        fixed_values.reserve(fixed_count);
        for (std::size_t i = 0; i < fixed_count; ++i) {
            const int destination = allocate_register();
            compile_expr_into(*statement.values[i], destination);
            fixed_values.push_back(destination);
        }
        const int result_base = fixed_values.empty() ? 0 : fixed_values.front();
        emit(iYieldVarargs(result_base, static_cast<int>(fixed_count)));
        return;
    }

    if (statement.values.size() == 1) {
        emit(iYieldValue(compile_expr(*statement.values.front())));
        return;
    }

    const std::vector<int> values = compile_value_list(statement.values, statement.values.size());
    const int result_base = values.empty() ? 0 : values.front();
    emit(iYieldValues(result_base, static_cast<int>(values.size())));
}

void Compiler::compile_closure_into(int destination, const std::vector<std::string>& parameters, bool variadic,
    const StatementList& body, std::string_view name) {
    const std::size_t prototype_index = compile_function_prototype(parameters, variadic, body, name);
    emit(iMakeClosure(destination, static_cast<int>(prototype_index)));
}

std::size_t Compiler::compile_function_prototype(const std::vector<std::string>& parameters, bool variadic,
    const StatementList& body, std::string_view name) {
    const std::size_t arity = parameters.size();
    if (arity > MASK_C) {
        throw CompileError("too many function parameters");
    }
    if (active_unit->function_prototypes.size() > MASK_Bx) {
        throw CompileError("too many function prototypes");
    }

    const std::size_t prototype_index = active_unit->function_prototypes.size();
    active_unit->function_prototypes.emplace_back();
    FunctionPrototype& prototype = active_unit->function_prototypes.back();
    if (include_debug_info && !name.empty()) {
        prototype.name = vm.make_string_value(name);
    }
    prototype.arity = arity;
    prototype.variadic = variadic;
    FunctionContext child(active_context, true, prototype_index);
    child.variadic = variadic;
    FunctionContext* outer = active_context;
    active_context = &child;
    try {
        LocalScope& parameter_scope = active_context->scopes.back();
        for (const std::string& parameter : parameters) {
            if (parameter_scope.locals.find(parameter) != parameter_scope.locals.end()) {
                throw CompileError("duplicate function parameter '" + parameter + "'");
            }
            const int slot = allocate_local_register();
            parameter_scope.locals.emplace(parameter, slot);
            record_local_debug_info(parameter, slot);
        }
        compile_statements(body);
        emit_null_return();
        finalize_returns();
        close_function_debug_info();
    } catch (...) {
        active_context = outer;
        throw;
    }
    active_context = outer;
    FunctionPrototype& completed = active_unit->function_prototypes[prototype_index];
    completed.upvalues = std::move(child.upvalues);
    if (include_debug_info) {
        for (std::size_t i = 0; i < completed.upvalues.size(); ++i) {
            completed.upvalues[i].name = vm.make_string_value(child.upvalue_names[i]);
        }
    }
    completed.stack_size = static_cast<std::size_t>(child.max_register_top);
    return prototype_index;
}

int Compiler::compile_function_expression(const FunctionExpr& expression, int destination, std::string_view name) {
    const int result = destination >= 0 ? destination : allocate_register();
    compile_closure_into(result, expression.parameters, expression.variadic, expression.body, name);
    return result;
}

ClassMethodPrototype Compiler::compile_class_method(const ClassMethod& method, std::string_view class_name) {
    last_source_line = method.line;
    const SourceLineGuard source_line(current_line, method.line);
    // A method is an ordinary closure.  Its receiver is the first explicit
    // parameter for fixed-arity methods.  Variadic methods receive the
    // receiver as the first value in `...`.
    if (!method.variadic && method.parameters.empty()) {
        throw CompileError("method '" + method.name + "' must declare a receiver parameter");
    }
    const std::string function_name = std::string(class_name) + "." + method.name;
    const std::size_t function =
        compile_function_prototype(method.parameters, method.variadic, method.body, function_name);
    return ClassMethodPrototype{vm.make_string_value(method.name), function};
}

void Compiler::compile_class_definition(const ClassDefinitionStatement& statement) {
    if (is_repl_root_scope()) {
        declare_repl_variable(statement.name);

        const int null_value = allocate_register();
        emit(iLoadConst(null_value, add_constant(Value::null())));
        int temporary_top = active_context->next_register;
        set_repl_variable(statement.name, null_value);
        restore_register_top(temporary_top);
        release_temporaries();

        if (active_unit->class_prototypes.size() > MASK_Bx) {
            throw CompileError("too many class prototypes");
        }
        std::unordered_map<std::string, bool> member_names;
        for (const ClassMethod& method : statement.methods) {
            if (!member_names.emplace(method.name, true).second) {
                throw CompileError("duplicate class member '" + method.name + "'");
            }
        }

        const int destination = allocate_register();
        std::optional<int> base;
        if (statement.base_name.has_value()) {
            base = compile_identifier(*statement.base_name);
        }

        const std::size_t prototype_index = active_unit->class_prototypes.size();
        active_unit->class_prototypes.emplace_back();
        ClassPrototype& prototype = active_unit->class_prototypes.back();
        prototype.name = vm.make_string_value(statement.name);
        for (const ClassMethod& method : statement.methods) {
            prototype.methods.push_back(compile_class_method(method, statement.name));
        }

        emit(iMakeClass(destination, static_cast<int>(prototype_index)));
        if (base.has_value()) {
            emit(iSetClassBase(destination, *base));
        }
        temporary_top = active_context->next_register;
        set_repl_variable(statement.name, destination);
        restore_register_top(temporary_top);
        return;
    }

    LocalScope& scope = active_context->scopes.back();
    if (scope.locals.find(statement.name) != scope.locals.end()) {
        throw CompileError("variable '" + statement.name + "' is already declared");
    }
    if (active_unit->class_prototypes.size() > MASK_Bx) {
        throw CompileError("too many class prototypes");
    }

    std::unordered_map<std::string, bool> member_names;
    for (const ClassMethod& method : statement.methods) {
        if (!member_names.emplace(method.name, true).second) {
            throw CompileError("duplicate class member '" + method.name + "'");
        }
    }

    // Class 名字是当前 scope 的持久 local。先为它保留槽，确保 extends
    // 求值产生的临时值位于 local 之后并能在语句末尾安全回收。
    const int destination = allocate_local_register();

    std::optional<int> base;
    if (statement.base_name.has_value()) {
        base = compile_identifier(*statement.base_name);
    }

    // Class 保存方法 ClosureObject。方法可以捕获类定义处的外层变量；
    // 对象状态通过第一个 receiver 形参上的动态字段访问。
    const std::size_t prototype_index = active_unit->class_prototypes.size();
    active_unit->class_prototypes.emplace_back();
    ClassPrototype& prototype = active_unit->class_prototypes.back();
    prototype.name = vm.make_string_value(statement.name);
    for (const ClassMethod& method : statement.methods) {
        prototype.methods.push_back(compile_class_method(method, statement.name));
    }

    emit(iMakeClass(destination, static_cast<int>(prototype_index)));
    if (base.has_value()) {
        emit(iSetClassBase(destination, *base));
    }
    scope.locals.emplace(statement.name, destination);
    record_local_debug_info(statement.name, destination);
}

} // namespace alang
