#include "alang/parser.h"

namespace alang {
namespace {

struct CompoundOperator {
    std::string_view token;
    std::string_view binary;
};

constexpr CompoundOperator COMPOUND_OPERATORS[] = {
    {"+=", "+"},
    {"-=", "-"},
    {"*=", "*"},
    {"/=", "/"},
    {"//=", "//"},
    {"%=", "%"},
    {"&=", "&"},
    {"|=", "|"},
    {"~=", "~"},
    {"<<=", "<<"},
    {">>=", ">>"},
    {"??=", "??"},
};

std::string_view compound_binary_operator(std::string_view token) {
    for (const CompoundOperator& item : COMPOUND_OPERATORS) {
        if (item.token == token) {
            return item.binary;
        }
    }
    return {};
}

template <typename Node> std::unique_ptr<Node> at(std::unique_ptr<Node> node, const Token& token) {
    node->line = token.line;
    node->column = token.column;
    return node;
}

} // namespace

std::unique_ptr<Expr> Parser::parse_exp() {
    std::unique_ptr<Expr> expression = parse_subexpr(0);
    expect_end("expression");
    return expression;
}

std::unique_ptr<Statement> Parser::parse_statement() {
    consume_statement_separators();
    if (tokens.done()) {
        expected("statement");
    }
    std::unique_ptr<Statement> statement = parse_statement_body();
    consume_statement_separators();
    expect_end("statement");
    return statement;
}

StatementList Parser::parse_program() {
    StatementList statements;
    consume_statement_separators();
    while (!tokens.done()) {
        statements.push_back(parse_statement_body());
        if (tokens.done()) {
            break;
        }
        if (consume_statement_separators() == 0) {
            expected("newline or ';'");
        }
    }
    return statements;
}

std::unique_ptr<Statement> Parser::parse_statement_body() {
    const Token start = tokens.get();
    return at(parse_statement_body_raw(), start);
}

std::unique_ptr<Statement> Parser::parse_statement_body_raw() {
    if (is_op("{")) {
        return parse_block_statement();
    }
    if (is_key("var")) {
        return parse_var_decl();
    }
    if (is_key("class")) {
        return parse_class_definition();
    }
    if (is_key("if")) {
        return parse_if_statement();
    }
    if (is_key("while")) {
        return parse_while_statement();
    }
    if (is_key("for")) {
        return parse_for_statement();
    }
    if (is_key("fun")) {
        return parse_function_definition();
    }
    if (is_key("return")) {
        return parse_return_statement();
    }
    if (is_key("yield")) {
        return parse_yield_statement();
    }
    if (is_key("break")) {
        tokens.next();
        return std::make_unique<BreakStatement>();
    }
    if (is_key("continue")) {
        tokens.next();
        return std::make_unique<ContinueStatement>();
    }
    if (is_type(TokenType::Id)) {
        return parse_assignment_or_expression_statement();
    }
    expected("statement");
}

std::unique_ptr<Statement> Parser::parse_block_statement() { return std::make_unique<BlockStatement>(parse_block()); }

void Parser::expect_end(std::string_view construct) const {
    if (!tokens.done()) {
        const Token& token = tokens.get();
        throw ParseError(token.line, token.column,
            "unexpected token '" + token.text + "' after " + std::string(construct));
    }
}

bool Parser::take_op(std::string_view op) {
    if (!is_op(op)) {
        return false;
    }
    tokens.next();
    return true;
}

std::size_t Parser::consume_statement_separators() {
    std::size_t count = 0;
    while (is_newline() || is_op(";")) {
        tokens.next();
        ++count;
    }
    return count;
}

void Parser::consume_newlines() {
    while (is_newline()) {
        tokens.next();
    }
}

bool Parser::take_branch_keyword(std::string_view keyword) {
    if (is_key(keyword)) {
        tokens.next();
        return true;
    }
    if (!is_newline()) {
        return false;
    }

    TokenStream lookahead = tokens;
    while (!lookahead.done() && lookahead.get().type == TokenType::Newline) {
        lookahead.next();
    }
    if (lookahead.done() || lookahead.get().type != TokenType::Key || lookahead.get().text != keyword) {
        return false;
    }

    consume_newlines();
    tokens.next();
    return true;
}

bool Parser::is_unary_op() const noexcept {
    if (tokens.done() || tokens.get().type != TokenType::Op) {
        return false;
    }
    for (const std::string_view op : UNARY_OPERATORS) {
        if (tokens.get().text == op) {
            return true;
        }
    }
    return false;
}

Token Parser::expect_type(TokenType type, std::string_view description) {
    consume_newlines();
    if (!is_type(type)) {
        expected(description);
    }
    return tokens.consume();
}

void Parser::expect_op(std::string_view op) {
    consume_newlines();
    if (!take_op(op)) {
        expected("'" + std::string(op) + "'");
    }
}

std::unique_ptr<Statement> Parser::parse_var_decl() {
    tokens.next(); // var
    std::vector<std::string> names;
    names.push_back(expect_type(TokenType::Id, "identifier").text);
    while (take_op(",")) {
        names.push_back(expect_type(TokenType::Id, "identifier").text);
    }
    expect_op("=");
    return std::make_unique<VarDeclStatement>(std::move(names), parse_expression_list());
}

std::unique_ptr<Statement> Parser::parse_assignment_or_expression_statement() {
    const Token start = tokens.get();
    std::unique_ptr<Expr> target = parse_subexpr(0);
    if (is_op(",")) {
        if (target->type != ExprType::Identifier) {
            throw ParseError(start.line, start.column, "multiple assignment targets must be variables");
        }

        std::vector<std::string> names;
        names.push_back(std::move(static_cast<IdentifierExpr&>(*target).name));
        while (take_op(",")) {
            names.push_back(expect_type(TokenType::Id, "assignment target").text);
        }
        expect_op("=");
        return std::make_unique<AssignStatement>(std::move(names), parse_expression_list());
    }
    const std::string_view compound_op =
        is_type(TokenType::Op) ? compound_binary_operator(tokens.get().text) : std::string_view{};
    if (is_op("=") || !compound_op.empty()) {
        tokens.next();
        if (!compound_op.empty()) {
            if (target->type != ExprType::Identifier && target->type != ExprType::Member &&
                target->type != ExprType::Index) {
                throw ParseError(start.line, start.column, "assignment target must be a variable, member, or index");
            }
            return std::make_unique<CompoundAssignStatement>(
                std::move(target), std::string(compound_op), parse_subexpr(0));
        }
        if (target->type == ExprType::Identifier) {
            std::string name = std::move(static_cast<IdentifierExpr&>(*target).name);
            std::vector<std::string> names;
            names.push_back(std::move(name));
            return std::make_unique<AssignStatement>(std::move(names), parse_expression_list());
        }
        if (target->type == ExprType::Member) {
            auto& member = static_cast<MemberExpr&>(*target);
            std::unique_ptr<Expr> object = std::move(member.object);
            std::string name = std::move(member.name);
            std::unique_ptr<Expr> value = parse_subexpr(0);
            return std::make_unique<MemberAssignStatement>(std::move(object), std::move(name), std::move(value));
        }
        if (target->type == ExprType::Index) {
            auto& index = static_cast<IndexExpr&>(*target);
            std::unique_ptr<Expr> object = std::move(index.object);
            std::unique_ptr<Expr> key = std::move(index.key);
            std::unique_ptr<Expr> value = parse_subexpr(0);
            return std::make_unique<IndexAssignStatement>(std::move(object), std::move(key), std::move(value));
        }
        throw ParseError(start.line, start.column, "assignment target must be a variable, member, or index");
    }
    if (target->type != ExprType::Call) {
        if (target->type == ExprType::Identifier) {
            expected("'='");
        }
        throw ParseError(start.line, start.column, "only a function call can be used as an expression statement");
    }
    return std::make_unique<ExpressionStatement>(std::move(target));
}

std::vector<std::unique_ptr<Expr>> Parser::parse_expression_list() {
    std::vector<std::unique_ptr<Expr>> values;
    values.push_back(parse_subexpr(0));
    while (take_op(",")) {
        values.push_back(parse_subexpr(0));
    }
    return values;
}

IfBranch Parser::parse_if_branch() {
    expect_op("(");
    std::unique_ptr<Expr> condition = parse_subexpr(0);
    expect_op(")");
    consume_newlines();
    return IfBranch(std::move(condition), parse_block());
}

StatementList Parser::parse_block() {
    expect_op("{");
    StatementList statements;
    consume_statement_separators();
    while (!take_op("}")) {
        if (tokens.done()) {
            expected("statement or '}'");
        }
        statements.push_back(parse_statement_body());
        if (take_op("}")) {
            break;
        }
        if (consume_statement_separators() == 0) {
            expected("newline, ';', or '}'");
        }
    }
    return statements;
}

std::unique_ptr<Statement> Parser::parse_if_statement() {
    tokens.next(); // if

    std::vector<IfBranch> branches;
    branches.push_back(parse_if_branch());
    while (take_branch_keyword("elseif")) {
        branches.push_back(parse_if_branch());
    }

    std::optional<StatementList> else_body;
    if (take_branch_keyword("else")) {
        consume_newlines();
        else_body = parse_block();
    }

    return std::make_unique<IfStatement>(std::move(branches), std::move(else_body));
}

std::unique_ptr<Statement> Parser::parse_while_statement() {
    tokens.next(); // while
    expect_op("(");
    std::unique_ptr<Expr> condition = parse_subexpr(0);
    expect_op(")");
    consume_newlines();
    return std::make_unique<WhileStatement>(std::move(condition), parse_block());
}

std::unique_ptr<Statement> Parser::parse_for_statement() {
    tokens.next(); // for
    expect_op("(");
    std::vector<std::string> names;
    names.push_back(expect_type(TokenType::Id, "iteration variable").text);
    while (take_op(",")) {
        names.push_back(expect_type(TokenType::Id, "iteration variable").text);
    }
    if (!is_key("in")) {
        expected("'in'");
    }
    tokens.next();
    std::unique_ptr<Expr> iterator = parse_subexpr(0);
    expect_op(")");
    consume_newlines();
    return std::make_unique<ForStatement>(std::move(names), std::move(iterator), parse_block());
}

std::vector<std::string> Parser::parse_parameter_list(bool& variadic) {
    expect_op("(");
    variadic = false;
    std::vector<std::string> parameters;
    if (!take_op(")")) {
        while (true) {
            if (take_op("...")) {
                variadic = true;
                expect_op(")");
                break;
            }
            parameters.push_back(expect_type(TokenType::Id, "parameter name").text);
            if (take_op(")")) {
                break;
            }
            expect_op(",");
        }
    }
    return parameters;
}

std::unique_ptr<Statement> Parser::parse_function_definition() {
    const Token start = tokens.consume(); // fun
    std::vector<std::string> names;
    names.push_back(expect_type(TokenType::Id, "function name").text);
    std::vector<std::unique_ptr<Expr>> values;
    values.push_back(at(parse_function_after_keyword(), start));
    return std::make_unique<VarDeclStatement>(std::move(names), std::move(values));
}

std::unique_ptr<Expr> Parser::parse_function_after_keyword() {
    bool variadic = false;
    std::vector<std::string> parameters = parse_parameter_list(variadic);
    consume_newlines();
    if (is_op("=>")) {
        return parse_arrow_function_after_parameters(std::move(parameters), variadic);
    }
    return std::make_unique<FunctionExpr>(std::move(parameters), variadic, parse_block());
}

std::unique_ptr<Expr> Parser::parse_arrow_function_after_parameters(
    std::vector<std::string> parameters, bool variadic) {
    const Token arrow = tokens.consume(); // =>
    std::vector<std::unique_ptr<Expr>> results;
    results.push_back(parse_subexpr(0));
    StatementList body;
    body.push_back(at(std::make_unique<ReturnStatement>(std::move(results)), arrow));
    return std::make_unique<FunctionExpr>(std::move(parameters), variadic, std::move(body));
}

bool Parser::is_parenthesized_arrow() const {
    if (!is_op("(")) {
        return false;
    }
    TokenStream lookahead = tokens;
    lookahead.next(); // (
    if (!lookahead.done() && lookahead.get().type == TokenType::Id) {
        while (true) {
            lookahead.next();
            if (lookahead.done() || lookahead.get().type != TokenType::Op || lookahead.get().text != ",") {
                break;
            }
            lookahead.next();
            if (!lookahead.done() && lookahead.get().type == TokenType::Op && lookahead.get().text == "...") {
                break;
            }
            if (lookahead.done() || lookahead.get().type != TokenType::Id) {
                return false;
            }
        }
    }
    if (!lookahead.done() && lookahead.get().type == TokenType::Op && lookahead.get().text == "...") {
        lookahead.next();
    }
    if (lookahead.done() || lookahead.get().type != TokenType::Op || lookahead.get().text != ")") {
        return false;
    }
    lookahead.next();
    while (!lookahead.done() && lookahead.get().type == TokenType::Newline) {
        lookahead.next();
    }
    return !lookahead.done() && lookahead.get().type == TokenType::Op && lookahead.get().text == "=>";
}

std::unique_ptr<Expr> Parser::parse_function_expression() {
    const Token start = tokens.consume(); // fun
    return at(parse_function_after_keyword(), start);
}

ClassMethod Parser::parse_class_method() {
    const Token start = tokens.consume(); // fun
    std::string name = expect_type(TokenType::Id, "method name").text;
    bool variadic = false;
    std::vector<std::string> parameters = parse_parameter_list(variadic);
    consume_newlines();
    ClassMethod method(std::move(name), std::move(parameters), variadic, parse_block());
    method.line = start.line;
    method.column = start.column;
    return method;
}

std::unique_ptr<Statement> Parser::parse_class_definition() {
    tokens.next(); // class
    std::string name = expect_type(TokenType::Id, "class name").text;
    std::optional<std::string> base_name;
    if (is_key("extends")) {
        tokens.next();
        base_name = expect_type(TokenType::Id, "base class name").text;
    }
    consume_newlines();
    expect_op("{");

    std::vector<ClassMethod> methods;
    consume_statement_separators();
    while (!take_op("}")) {
        if (tokens.done()) {
            expected("class member or '}'");
        }
        if (is_key("fun")) {
            methods.push_back(parse_class_method());
        } else {
            expected("class method");
        }

        if (take_op("}")) {
            break;
        }
        if (consume_statement_separators() == 0) {
            expected("newline, ';', or '}'");
        }
    }

    return std::make_unique<ClassDefinitionStatement>(std::move(name), std::move(base_name), std::move(methods));
}

std::unique_ptr<Statement> Parser::parse_return_statement() {
    tokens.next(); // return
    if (tokens.done() || is_newline() || is_op(";") || is_op("}")) {
        return std::make_unique<ReturnStatement>(std::vector<std::unique_ptr<Expr>>{});
    }
    return std::make_unique<ReturnStatement>(parse_expression_list());
}

std::unique_ptr<Statement> Parser::parse_yield_statement() {
    tokens.next(); // yield
    if (tokens.done() || is_newline() || is_op(";") || is_op("}")) {
        return std::make_unique<YieldStatement>(std::vector<std::unique_ptr<Expr>>{});
    }
    return std::make_unique<YieldStatement>(parse_expression_list());
}

const BinaryPriority* Parser::current_binary_priority() const noexcept {
    if (tokens.done() || tokens.get().type != TokenType::Op) {
        return nullptr;
    }

    for (const BinaryPriority& priority : BINARY_PRIORITIES) {
        if (tokens.get().text == priority.op) {
            return &priority;
        }
    }
    return nullptr;
}

std::unique_ptr<Expr> Parser::parse_subexpr(std::uint8_t limit) {
    consume_newlines();
    std::unique_ptr<Expr> left;

    // 对应 Lua 的 getunopr + subexpr(UNARY_PRIORITY)。
    if (is_unary_op()) {
        const Token token = tokens.consume();
        left = at(std::make_unique<UnaryExpr>(token.text, parse_subexpr(UNARY_PRIORITY)), token);
    } else {
        left = parse_priority_primary();
    }

    // 当前运算符的左绑定强度必须严格高于调用者给出的下限。
    const BinaryPriority* priority = current_binary_priority();
    while (priority != nullptr && priority->left > limit) {
        const Token token = tokens.consume();
        std::unique_ptr<Expr> right = parse_subexpr(priority->right);
        left = at(std::make_unique<BinaryExpr>(token.text, std::move(left), std::move(right)), token);
        priority = current_binary_priority();
    }

    if (limit == 0 && is_op("?")) {
        const Token token = tokens.consume();
        std::unique_ptr<Expr> true_branch = parse_subexpr(0);
        consume_newlines();
        expect_op(":");
        std::unique_ptr<Expr> false_branch = parse_subexpr(0);
        left = at(std::make_unique<ConditionalExpr>(
                      std::move(left), std::move(true_branch), std::move(false_branch)), token);
    }

    return left;
}

std::unique_ptr<Expr> Parser::parse_priority_primary() {
    std::unique_ptr<Expr> expression = parse_primary_atom();
    if (expression->type == ExprType::New && is_op("(")) {
        const Token& token = tokens.get();
        throw ParseError(token.line, token.column, "new does not take arguments or parentheses");
    }
    while (true) {
        if (is_op(".")) {
            const Token start = tokens.consume();
            std::string name = expect_type(TokenType::Id, "member name").text;
            expression = at(std::make_unique<MemberExpr>(std::move(expression), std::move(name)), start);
            continue;
        }
        if (is_op("[")) {
            const Token start = tokens.consume();
            std::unique_ptr<Expr> key = parse_subexpr(0);
            expect_op("]");
            expression = at(std::make_unique<IndexExpr>(std::move(expression), std::move(key)), start);
            continue;
        }
        if (is_op("(")) {
            const Token start = tokens.consume();
            std::vector<std::unique_ptr<Expr>> arguments;
            if (!take_op(")")) {
                while (true) {
                    arguments.push_back(parse_subexpr(0));
                    if (take_op(")")) {
                        break;
                    }
                    expect_op(",");
                }
            }
            expression = at(std::make_unique<CallExpr>(std::move(expression), std::move(arguments)), start);
            continue;
        }
        break;
    }
    return expression;
}

std::unique_ptr<Expr> Parser::parse_primary_atom() {
    if (is_parenthesized_arrow()) {
        const Token start = tokens.get();
        bool variadic = false;
        std::vector<std::string> parameters = parse_parameter_list(variadic);
        consume_newlines();
        return at(parse_arrow_function_after_parameters(std::move(parameters), variadic), start);
    }
    if (take_op("(")) {
        std::unique_ptr<Expr> expression = parse_subexpr(0);
        if (!take_op(")")) {
            expected("')'");
        }
        expression->parenthesized = true;
        return expression;
    }
    if (is_key("new")) {
        const Token start = tokens.consume();
        return at(std::make_unique<NewExpr>(expect_type(TokenType::Id, "class variable").text), start);
    }
    if (is_key("fun")) {
        return parse_function_expression();
    }
    if (is_op("{")) {
        return parse_object_expression();
    }
    if (is_op("[")) {
        return parse_array_expression();
    }
    if (is_op("...")) {
        const Token start = tokens.consume();
        return at(std::make_unique<VarargsExpr>(), start);
    }
    if (is_type(TokenType::Id)) {
        const Token start = tokens.consume();
        if (is_op("=>")) {
            return at(parse_arrow_function_after_parameters({start.text}, false), start);
        }
        return at(std::make_unique<IdentifierExpr>(start.text), start);
    }
    return parse_literal();
}

std::unique_ptr<Expr> Parser::parse_object_expression() {
    const Token start = tokens.consume(); // {
    std::vector<ObjectField> fields;
    consume_newlines();
    if (take_op("}")) {
        return at(std::make_unique<ObjectExpr>(std::move(fields)), start);
    }

    while (true) {
        std::unique_ptr<Expr> key;
        if (is_op(".")) {
            const Token dot = tokens.consume();
            Token name = expect_type(TokenType::Id, "field name");
            key = at(std::make_unique<LiteralExpr>(std::move(name.text)), dot);
        } else {
            key = parse_subexpr(0);
        }

        consume_newlines();
        expect_op(":");
        consume_newlines();
        std::unique_ptr<Expr> value = parse_subexpr(0);
        fields.emplace_back(std::move(key), std::move(value));

        consume_newlines();
        if (take_op("}")) {
            break;
        }
        expect_op(",");
        consume_newlines();
        if (take_op("}")) {
            break;
        }
    }
    return at(std::make_unique<ObjectExpr>(std::move(fields)), start);
}

std::unique_ptr<Expr> Parser::parse_array_expression() {
    const Token start = tokens.consume(); // [
    std::vector<std::unique_ptr<Expr>> elements;
    if (take_op("]")) {
        return at(std::make_unique<ArrayExpr>(std::move(elements)), start);
    }

    while (true) {
        elements.push_back(parse_subexpr(0));
        if (take_op("]")) {
            break;
        }
        expect_op(",");
        if (take_op("]")) {
            break;
        }
    }
    return at(std::make_unique<ArrayExpr>(std::move(elements)), start);
}

std::unique_ptr<Expr> Parser::parse_literal() {
    if (tokens.done()) {
        expected("literal");
    }

    Token token = tokens.consume();
    switch (token.type) {
        case TokenType::Int:
        case TokenType::Float:
        case TokenType::String:
            return at(std::make_unique<LiteralExpr>(std::move(token.value)), token);
        case TokenType::Key:
            if (token.text == "null") {
                return at(std::make_unique<LiteralExpr>(nullptr), token);
            }
            if (token.text == "true") {
                return at(std::make_unique<LiteralExpr>(true), token);
            }
            if (token.text == "false") {
                return at(std::make_unique<LiteralExpr>(false), token);
            }
            break;
        case TokenType::Id:
        case TokenType::Op:
        case TokenType::Newline:
            break;
    }

    throw ParseError(token.line, token.column, "expected literal, got '" + token.text + "'");
}

} // namespace alang
