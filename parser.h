#pragma once

#include "token.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace alang {

struct BinaryPriority {
    std::string_view op;
    std::uint8_t left;
    std::uint8_t right;
};

// 不写数组长度，增加运算符时只需追加一项。
inline constexpr BinaryPriority BINARY_PRIORITIES[] = {
    {"+", 10, 10},
    {"-", 10, 10},
    {"*", 11, 11},
    {"%", 11, 11},
    {"/", 11, 11},
    {"//", 11, 11},
    {"&", 6, 6},
    {"|", 4, 4},
    {"~", 5, 5},
    {"<<", 7, 7},
    {">>", 7, 7},
    {"..", 9, 8},
    {"==", 3, 3},
    {"<", 3, 3},
    {"<=", 3, 3},
    {"!=", 3, 3},
    {">", 3, 3},
    {">=", 3, 3},
    {"and", 2, 2},
    {"or", 1, 1},
};

inline constexpr std::string_view UNARY_OPERATORS[] = {
    "+", "-", "~", "!",
};

inline constexpr std::uint8_t UNARY_PRIORITY = 12;

enum class ExprType {
    Literal,
    Identifier,
    New,
    Function,
    Unary,
    Binary,
    Member,
    Call,
};

struct Expr {
    explicit Expr(ExprType type) : type(type) {}
    virtual ~Expr() = default;

    Expr(const Expr&) = delete;
    Expr& operator=(const Expr&) = delete;

    ExprType type;
};

using LiteralValue = std::variant<
    std::nullptr_t,
    bool,
    std::int64_t,
    double,
    std::string>;

struct LiteralExpr final : Expr {
    explicit LiteralExpr(LiteralValue value)
        : Expr(ExprType::Literal), value(std::move(value)) {}

    LiteralValue value;
};

struct IdentifierExpr final : Expr {
    explicit IdentifierExpr(std::string name)
        : Expr(ExprType::Identifier), name(std::move(name)) {}

    std::string name;
};

struct NewExpr final : Expr {
    explicit NewExpr(std::string class_variable)
        : Expr(ExprType::New), class_variable(std::move(class_variable)) {}

    std::string class_variable;
};

struct UnaryExpr final : Expr {
    UnaryExpr(std::string op, std::unique_ptr<Expr> operand)
        : Expr(ExprType::Unary),
          op(std::move(op)),
          operand(std::move(operand)) {}

    std::string op;
    std::unique_ptr<Expr> operand;
};

struct BinaryExpr final : Expr {
    BinaryExpr(
        std::string op,
        std::unique_ptr<Expr> left,
        std::unique_ptr<Expr> right)
        : Expr(ExprType::Binary),
          op(std::move(op)),
          left(std::move(left)),
          right(std::move(right)) {}

    std::string op;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;
};

struct MemberExpr final : Expr {
    MemberExpr(std::unique_ptr<Expr> object, std::string name)
        : Expr(ExprType::Member),
          object(std::move(object)),
          name(std::move(name)) {}

    std::unique_ptr<Expr> object;
    std::string name;
};

struct CallExpr final : Expr {
    CallExpr(
        std::unique_ptr<Expr> callee,
        std::vector<std::unique_ptr<Expr>> arguments)
        : Expr(ExprType::Call),
          callee(std::move(callee)),
          arguments(std::move(arguments)) {}

    std::unique_ptr<Expr> callee;
    std::vector<std::unique_ptr<Expr>> arguments;
};

enum class StatementType {
    VarDecl,
    Assign,
    MemberAssign,
    DebugPrint,
    If,
    While,
    Break,
    Continue,
    ClassDefinition,
    Return,
    Expression,
};

struct Statement {
    explicit Statement(StatementType type) : type(type) {}
    virtual ~Statement() = default;

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    StatementType type;
};

struct VarDeclStatement final : Statement {
    VarDeclStatement(std::string name, std::unique_ptr<Expr> initializer)
        : Statement(StatementType::VarDecl),
          name(std::move(name)),
          initializer(std::move(initializer)) {}

    std::string name;
    std::unique_ptr<Expr> initializer;
};

struct AssignStatement final : Statement {
    AssignStatement(
        std::vector<std::string> names,
        std::vector<std::unique_ptr<Expr>> values)
        : Statement(StatementType::Assign),
          names(std::move(names)),
          values(std::move(values)) {}

    std::vector<std::string> names;
    std::vector<std::unique_ptr<Expr>> values;
};

struct MemberAssignStatement final : Statement {
    MemberAssignStatement(
        std::unique_ptr<Expr> object,
        std::string name,
        std::unique_ptr<Expr> value)
        : Statement(StatementType::MemberAssign),
          object(std::move(object)),
          name(std::move(name)),
          value(std::move(value)) {}

    std::unique_ptr<Expr> object;
    std::string name;
    std::unique_ptr<Expr> value;
};

struct DebugPrintStatement final : Statement {
    explicit DebugPrintStatement(std::unique_ptr<Expr> expression)
        : Statement(StatementType::DebugPrint), expression(std::move(expression)) {}

    std::unique_ptr<Expr> expression;
};

using StatementList = std::vector<std::unique_ptr<Statement>>;

struct IfBranch {
    IfBranch(std::unique_ptr<Expr> condition, StatementList body)
        : condition(std::move(condition)), body(std::move(body)) {}

    std::unique_ptr<Expr> condition;
    StatementList body;
};

struct IfStatement final : Statement {
    IfStatement(
        std::vector<IfBranch> branches,
        std::optional<StatementList> else_body)
        : Statement(StatementType::If),
          branches(std::move(branches)),
          else_body(std::move(else_body)) {}

    std::vector<IfBranch> branches;
    std::optional<StatementList> else_body;
};

struct WhileStatement final : Statement {
    WhileStatement(std::unique_ptr<Expr> condition, StatementList body)
        : Statement(StatementType::While),
          condition(std::move(condition)),
          body(std::move(body)) {}

    std::unique_ptr<Expr> condition;
    StatementList body;
};

struct BreakStatement final : Statement {
    BreakStatement() : Statement(StatementType::Break) {}
};

struct ContinueStatement final : Statement {
    ContinueStatement() : Statement(StatementType::Continue) {}
};

struct ClassMethod {
    ClassMethod(
        std::string name,
        std::vector<std::string> parameters,
        StatementList body)
        : name(std::move(name)),
          parameters(std::move(parameters)),
          body(std::move(body)) {}

    std::string name;
    std::vector<std::string> parameters;
    StatementList body;
};

struct ClassDefinitionStatement final : Statement {
    ClassDefinitionStatement(
        std::string name,
        std::vector<ClassMethod> methods)
        : Statement(StatementType::ClassDefinition),
          name(std::move(name)),
          methods(std::move(methods)) {}

    std::string name;
    std::vector<ClassMethod> methods;
};

struct ReturnStatement final : Statement {
    explicit ReturnStatement(std::vector<std::unique_ptr<Expr>> values)
        : Statement(StatementType::Return),
          values(std::move(values)) {}

    std::vector<std::unique_ptr<Expr>> values;
};

struct ExpressionStatement final : Statement {
    explicit ExpressionStatement(std::unique_ptr<Expr> expression)
        : Statement(StatementType::Expression),
          expression(std::move(expression)) {}

    std::unique_ptr<Expr> expression;
};

struct FunctionExpr final : Expr {
    FunctionExpr(
        std::vector<std::string> parameters,
        StatementList body)
        : Expr(ExprType::Function),
          parameters(std::move(parameters)),
          body(std::move(body)) {}

    std::vector<std::string> parameters;
    StatementList body;
};

// 表达式使用 Lua 风格的优先级爬升算法；语句等更高层语法仍可使用递归下降。
class Parser {
public:
    explicit Parser(std::string_view source) : tokens_(source) {}

    std::unique_ptr<Expr> parse_exp() {
        std::unique_ptr<Expr> expression = parse_subexpr(0);
        expect_end("expression");
        return expression;
    }

    std::unique_ptr<Statement> parse_statement() {
        consume_statement_separators();
        if (tokens_.done()) {
            expected("statement");
        }
        std::unique_ptr<Statement> statement = parse_statement_body();
        consume_statement_separators();
        expect_end("statement");
        return statement;
    }

    StatementList parse_program() {
        StatementList statements;
        consume_statement_separators();
        while (!tokens_.done()) {
            statements.push_back(parse_statement_body());
            if (tokens_.done()) {
                break;
            }
            if (consume_statement_separators() == 0) {
                expected("newline or ';'");
            }
        }
        return statements;
    }

private:
    std::unique_ptr<Statement> parse_statement_body() {
        if (is_key("var")) {
            return parse_var_decl();
        }
        if (is_key("class")) {
            return parse_class_definition();
        }
        if (is_key("debugprint")) {
            return parse_debug_print();
        }
        if (is_key("if")) {
            return parse_if_statement();
        }
        if (is_key("while")) {
            return parse_while_statement();
        }
        if (is_key("fun")) {
            return parse_function_definition();
        }
        if (is_key("return")) {
            return parse_return_statement();
        }
        if (is_key("break")) {
            tokens_.next();
            return std::make_unique<BreakStatement>();
        }
        if (is_key("continue")) {
            tokens_.next();
            return std::make_unique<ContinueStatement>();
        }
        if (is_type(TokenType::Id)) {
            return parse_assignment_or_expression_statement();
        }
        expected("statement");
    }

    void expect_end(std::string_view construct) const {
        if (!tokens_.done()) {
            const Token& token = tokens_.get();
            throw ParseError(
                token.line,
                token.column,
                "unexpected token '" + token.text + "' after " +
                    std::string(construct));
        }
    }

    bool is_type(TokenType type) const noexcept {
        return !tokens_.done() && tokens_.get().type == type;
    }

    bool is_key(std::string_view key) const noexcept {
        return is_type(TokenType::Key) && tokens_.get().text == key;
    }

    bool is_op(std::string_view op) const noexcept {
        return !tokens_.done() &&
               tokens_.get().type == TokenType::Op &&
               tokens_.get().text == op;
    }

    bool take_op(std::string_view op) {
        if (!is_op(op)) {
            return false;
        }
        tokens_.next();
        return true;
    }

    bool is_newline() const noexcept {
        return is_type(TokenType::Newline);
    }

    std::size_t consume_statement_separators() {
        std::size_t count = 0;
        while (is_newline() || is_op(";")) {
            tokens_.next();
            ++count;
        }
        return count;
    }

    void consume_newlines() {
        while (is_newline()) {
            tokens_.next();
        }
    }

    bool take_branch_keyword(std::string_view keyword) {
        if (is_key(keyword)) {
            tokens_.next();
            return true;
        }
        if (!is_newline()) {
            return false;
        }

        TokenStream lookahead = tokens_;
        while (!lookahead.done() &&
               lookahead.get().type == TokenType::Newline) {
            lookahead.next();
        }
        if (lookahead.done() ||
            lookahead.get().type != TokenType::Key ||
            lookahead.get().text != keyword) {
            return false;
        }

        consume_newlines();
        tokens_.next();
        return true;
    }

    bool is_unary_op() const noexcept {
        if (tokens_.done() || tokens_.get().type != TokenType::Op) {
            return false;
        }
        for (const std::string_view op : UNARY_OPERATORS) {
            if (tokens_.get().text == op) {
                return true;
            }
        }
        return false;
    }

    [[noreturn]] void expected(std::string_view description) const {
        if (tokens_.done()) {
            throw ParseError(
                tokens_.line(),
                tokens_.column(),
                "expected " + std::string(description) + ", reached end of input");
        }
        const Token& token = tokens_.get();
        throw ParseError(
            token.line,
            token.column,
            "expected " + std::string(description) + ", got '" + token.text + "'");
    }

    Token expect_type(TokenType type, std::string_view description) {
        if (!is_type(type)) {
            expected(description);
        }
        return tokens_.consume();
    }

    void expect_op(std::string_view op) {
        if (!take_op(op)) {
            expected("'" + std::string(op) + "'");
        }
    }

    std::unique_ptr<Statement> parse_var_decl() {
        tokens_.next(); // var
        std::string name = expect_type(TokenType::Id, "identifier").text;
        expect_op("=");
        return std::make_unique<VarDeclStatement>(
            std::move(name),
            parse_subexpr(0));
    }

    std::unique_ptr<Statement> parse_assignment_or_expression_statement() {
        const Token start = tokens_.get();
        std::unique_ptr<Expr> target = parse_subexpr(0);
        if (is_op(",")) {
            if (target->type != ExprType::Identifier) {
                throw ParseError(
                    start.line,
                    start.column,
                    "multiple assignment targets must be variables");
            }

            std::vector<std::string> names;
            names.push_back(std::move(
                static_cast<IdentifierExpr&>(*target).name));
            while (take_op(",")) {
                names.push_back(
                    expect_type(TokenType::Id, "assignment target").text);
            }
            expect_op("=");
            return std::make_unique<AssignStatement>(
                std::move(names), parse_expression_list());
        }
        if (take_op("=")) {
            if (target->type == ExprType::Identifier) {
                std::string name = std::move(
                    static_cast<IdentifierExpr&>(*target).name);
                std::vector<std::string> names;
                names.push_back(std::move(name));
                return std::make_unique<AssignStatement>(
                    std::move(names), parse_expression_list());
            }
            if (target->type == ExprType::Member) {
                auto& member = static_cast<MemberExpr&>(*target);
                std::unique_ptr<Expr> object = std::move(member.object);
                std::string name = std::move(member.name);
                std::unique_ptr<Expr> value = parse_subexpr(0);
                return std::make_unique<MemberAssignStatement>(
                    std::move(object), std::move(name), std::move(value));
            }
            throw ParseError(
                start.line,
                start.column,
                "assignment target must be a variable or member");
        }
        if (target->type != ExprType::Call) {
            if (target->type == ExprType::Identifier) {
                expected("'='");
            }
            throw ParseError(
                start.line,
                start.column,
                "only a function call can be used as an expression statement");
        }
        return std::make_unique<ExpressionStatement>(std::move(target));
    }

    std::vector<std::unique_ptr<Expr>> parse_expression_list() {
        std::vector<std::unique_ptr<Expr>> values;
        values.push_back(parse_subexpr(0));
        while (take_op(",")) {
            values.push_back(parse_subexpr(0));
        }
        return values;
    }

    std::unique_ptr<Statement> parse_debug_print() {
        tokens_.next(); // debugprint
        return std::make_unique<DebugPrintStatement>(parse_subexpr(0));
    }

    IfBranch parse_if_branch() {
        expect_op("(");
        std::unique_ptr<Expr> condition = parse_subexpr(0);
        expect_op(")");
        consume_newlines();
        return IfBranch(std::move(condition), parse_block());
    }

    StatementList parse_block() {
        expect_op("{");
        StatementList statements;
        consume_statement_separators();
        while (!take_op("}")) {
            if (tokens_.done()) {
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

    std::unique_ptr<Statement> parse_if_statement() {
        tokens_.next(); // if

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

        return std::make_unique<IfStatement>(
            std::move(branches),
            std::move(else_body));
    }

    std::unique_ptr<Statement> parse_while_statement() {
        tokens_.next(); // while
        expect_op("(");
        std::unique_ptr<Expr> condition = parse_subexpr(0);
        expect_op(")");
        consume_newlines();
        return std::make_unique<WhileStatement>(
            std::move(condition),
            parse_block());
    }

    std::vector<std::string> parse_parameter_list() {
        expect_op("(");
        std::vector<std::string> parameters;
        if (!take_op(")")) {
            while (true) {
                parameters.push_back(
                    expect_type(TokenType::Id, "parameter name").text);
                if (take_op(")")) {
                    break;
                }
                expect_op(",");
            }
        }
        return parameters;
    }

    std::unique_ptr<Statement> parse_function_definition() {
        tokens_.next(); // fun
        std::string name = expect_type(TokenType::Id, "function name").text;
        return std::make_unique<VarDeclStatement>(
            std::move(name), parse_function_after_keyword());
    }

    std::unique_ptr<Expr> parse_function_after_keyword() {
        std::vector<std::string> parameters = parse_parameter_list();
        consume_newlines();
        return std::make_unique<FunctionExpr>(
            std::move(parameters), parse_block());
    }

    std::unique_ptr<Expr> parse_function_expression() {
        tokens_.next(); // fun
        return parse_function_after_keyword();
    }

    ClassMethod parse_class_method() {
        tokens_.next(); // fun
        std::string name = expect_type(TokenType::Id, "method name").text;
        std::vector<std::string> parameters = parse_parameter_list();
        consume_newlines();
        return ClassMethod(
            std::move(name), std::move(parameters), parse_block());
    }

    std::unique_ptr<Statement> parse_class_definition() {
        tokens_.next(); // class
        std::string name = expect_type(TokenType::Id, "class name").text;
        consume_newlines();
        expect_op("{");

        std::vector<ClassMethod> methods;
        consume_statement_separators();
        while (!take_op("}")) {
            if (tokens_.done()) {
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

        return std::make_unique<ClassDefinitionStatement>(
            std::move(name), std::move(methods));
    }

    std::unique_ptr<Statement> parse_return_statement() {
        tokens_.next(); // return
        if (tokens_.done() || is_newline() || is_op(";") || is_op("}")) {
            return std::make_unique<ReturnStatement>(
                std::vector<std::unique_ptr<Expr>>{});
        }
        return std::make_unique<ReturnStatement>(parse_expression_list());
    }

    const BinaryPriority* current_binary_priority() const noexcept {
        if (tokens_.done() || tokens_.get().type != TokenType::Op) {
            return nullptr;
        }

        for (const BinaryPriority& priority : BINARY_PRIORITIES) {
            if (tokens_.get().text == priority.op) {
                return &priority;
            }
        }
        return nullptr;
    }

    std::unique_ptr<Expr> parse_subexpr(std::uint8_t limit) {
        std::unique_ptr<Expr> left;

        // 对应 Lua 的 getunopr + subexpr(UNARY_PRIORITY)。
        if (is_unary_op()) {
            std::string op = tokens_.consume().text;
            left = std::make_unique<UnaryExpr>(
                std::move(op),
                parse_subexpr(UNARY_PRIORITY));
        } else {
            left = parse_priority_primary();
        }

        // 当前运算符的左绑定强度必须严格高于调用者给出的下限。
        const BinaryPriority* priority = current_binary_priority();
        while (priority != nullptr && priority->left > limit) {
            std::string op = tokens_.consume().text;
            std::unique_ptr<Expr> right = parse_subexpr(priority->right);
            left = std::make_unique<BinaryExpr>(
                std::move(op),
                std::move(left),
                std::move(right));
            priority = current_binary_priority();
        }

        return left;
    }

    std::unique_ptr<Expr> parse_priority_primary() {
        std::unique_ptr<Expr> expression = parse_primary_atom();
        if (expression->type == ExprType::New && is_op("(")) {
            const Token& token = tokens_.get();
            throw ParseError(
                token.line,
                token.column,
                "new does not take arguments or parentheses");
        }
        while (true) {
            if (take_op(".")) {
                std::string name =
                    expect_type(TokenType::Id, "member name").text;
                expression = std::make_unique<MemberExpr>(
                    std::move(expression),
                    std::move(name));
                continue;
            }
            if (take_op("(")) {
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
                expression = std::make_unique<CallExpr>(
                    std::move(expression),
                    std::move(arguments));
                continue;
            }
            break;
        }
        return expression;
    }

    std::unique_ptr<Expr> parse_primary_atom() {
        if (take_op("(")) {
            std::unique_ptr<Expr> expression = parse_subexpr(0);
            if (!take_op(")")) {
                expected("')'");
            }
            return expression;
        }
        if (is_key("new")) {
            tokens_.next();
            return std::make_unique<NewExpr>(
                expect_type(TokenType::Id, "class variable").text);
        }
        if (is_key("fun")) {
            return parse_function_expression();
        }
        if (is_type(TokenType::Id)) {
            return std::make_unique<IdentifierExpr>(tokens_.consume().text);
        }
        return parse_literal();
    }

    std::unique_ptr<Expr> parse_literal() {
        if (tokens_.done()) {
            expected("literal");
        }

        const Token token = tokens_.consume();
        switch (token.type) {
            case TokenType::Int:
                return std::make_unique<LiteralExpr>(parse_int(token));
            case TokenType::Float:
                return std::make_unique<LiteralExpr>(parse_float(token));
            case TokenType::String:
                return std::make_unique<LiteralExpr>(parse_string(token));
            case TokenType::Key:
                if (token.text == "null") {
                    return std::make_unique<LiteralExpr>(nullptr);
                }
                if (token.text == "true") {
                    return std::make_unique<LiteralExpr>(true);
                }
                if (token.text == "false") {
                    return std::make_unique<LiteralExpr>(false);
                }
                break;
            case TokenType::Id:
            case TokenType::Op:
            case TokenType::Newline:
                break;
        }

        throw ParseError(
            token.line,
            token.column,
            "expected literal, got '" + token.text + "'");
    }

    static std::string number_text(const Token& token) {
        std::string text;
        text.reserve(token.text.size());
        for (const char ch : token.text) {
            if (ch != '_') {
                text.push_back(ch);
            }
        }
        return text;
    }

    static std::int64_t parse_int(const Token& token) {
        try {
            std::size_t read = 0;
            const std::string text = number_text(token);
            const std::int64_t value = std::stoll(text, &read);
            if (read != text.size()) {
                throw std::invalid_argument("trailing character");
            }
            return value;
        } catch (const std::exception&) {
            throw ParseError(token.line, token.column, "integer literal is out of range");
        }
    }

    static double parse_float(const Token& token) {
        try {
            std::size_t read = 0;
            const std::string text = number_text(token);
            const double value = std::stod(text, &read);
            if (read != text.size()) {
                throw std::invalid_argument("trailing character");
            }
            return value;
        } catch (const std::exception&) {
            throw ParseError(token.line, token.column, "float literal is out of range");
        }
    }

    static std::string parse_string(const Token& token) {
        std::string value;
        value.reserve(token.text.size() - 2);
        for (std::size_t i = 1; i + 1 < token.text.size(); ++i) {
            if (token.text[i] == '\\') {
                // Token 状态机当前只允许 \'；未来转义可在这里继续解码。
                ++i;
            }
            value.push_back(token.text[i]);
        }
        return value;
    }

    TokenStream tokens_;
};

} // namespace alang
