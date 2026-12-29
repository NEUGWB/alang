#pragma once

#include "alang/token.h"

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
    {"+", 12, 12},
    {"-", 12, 12},
    {"*", 13, 13},
    {"%", 13, 13},
    {"/", 13, 13},
    {"//", 13, 13},
    {"&", 8, 8},
    {"|", 6, 6},
    {"~", 7, 7},
    {"<<", 9, 9},
    {">>", 9, 9},
    {"==", 5, 5},
    {"<", 5, 5},
    {"<=", 5, 5},
    {"!=", 5, 5},
    {">", 5, 5},
    {">=", 5, 5},
    {"is", 5, 5},
    {"and", 4, 4},
    {"or", 3, 3},
    {"??", 2, 1},
};

inline constexpr std::string_view UNARY_OPERATORS[] = {
    "+",
    "-",
    "~",
    "!",
};

inline constexpr std::uint8_t UNARY_PRIORITY = 14;

enum class ExprType {
    Literal,
    Identifier,
    Varargs,
    New,
    Object,
    Array,
    Function,
    Unary,
    Binary,
    Conditional,
    Member,
    Index,
    Call,
};

struct Expr {
    explicit Expr(ExprType type) : type(type) {}
    virtual ~Expr() = default;

    Expr(const Expr&) = delete;
    Expr& operator=(const Expr&) = delete;

    ExprType type;
    std::size_t line{1};
    std::size_t column{1};
    bool parenthesized{false};
};

struct LiteralExpr final : Expr {
    explicit LiteralExpr(LiteralValue value) : Expr(ExprType::Literal), value(std::move(value)) {}

    LiteralValue value;
};

struct IdentifierExpr final : Expr {
    explicit IdentifierExpr(std::string name) : Expr(ExprType::Identifier), name(std::move(name)) {}

    std::string name;
};

struct VarargsExpr final : Expr {
    VarargsExpr() : Expr(ExprType::Varargs) {}
};

struct NewExpr final : Expr {
    explicit NewExpr(std::string class_variable) : Expr(ExprType::New), class_variable(std::move(class_variable)) {}

    std::string class_variable;
};

struct ObjectField {
    ObjectField(std::unique_ptr<Expr> key, std::unique_ptr<Expr> value)
        : key(std::move(key)), value(std::move(value)) {}

    std::unique_ptr<Expr> key;
    std::unique_ptr<Expr> value;
};

struct ObjectExpr final : Expr {
    explicit ObjectExpr(std::vector<ObjectField> fields) : Expr(ExprType::Object), fields(std::move(fields)) {}

    std::vector<ObjectField> fields;
};

struct ArrayExpr final : Expr {
    explicit ArrayExpr(std::vector<std::unique_ptr<Expr>> elements)
        : Expr(ExprType::Array), elements(std::move(elements)) {}

    std::vector<std::unique_ptr<Expr>> elements;
};

struct UnaryExpr final : Expr {
    UnaryExpr(std::string op, std::unique_ptr<Expr> operand)
        : Expr(ExprType::Unary), op(std::move(op)), operand(std::move(operand)) {}

    std::string op;
    std::unique_ptr<Expr> operand;
};

struct BinaryExpr final : Expr {
    BinaryExpr(std::string op, std::unique_ptr<Expr> left, std::unique_ptr<Expr> right)
        : Expr(ExprType::Binary), op(std::move(op)), left(std::move(left)), right(std::move(right)) {}

    std::string op;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;
};

struct ConditionalExpr final : Expr {
    ConditionalExpr(std::unique_ptr<Expr> condition, std::unique_ptr<Expr> true_branch,
        std::unique_ptr<Expr> false_branch)
        : Expr(ExprType::Conditional), condition(std::move(condition)), true_branch(std::move(true_branch)),
          false_branch(std::move(false_branch)) {}

    std::unique_ptr<Expr> condition;
    std::unique_ptr<Expr> true_branch;
    std::unique_ptr<Expr> false_branch;
};

struct MemberExpr final : Expr {
    MemberExpr(std::unique_ptr<Expr> object, std::string name)
        : Expr(ExprType::Member), object(std::move(object)), name(std::move(name)) {}

    std::unique_ptr<Expr> object;
    std::string name;
};

struct IndexExpr final : Expr {
    IndexExpr(std::unique_ptr<Expr> object, std::unique_ptr<Expr> key)
        : Expr(ExprType::Index), object(std::move(object)), key(std::move(key)) {}

    std::unique_ptr<Expr> object;
    std::unique_ptr<Expr> key;
};

struct CallExpr final : Expr {
    CallExpr(std::unique_ptr<Expr> callee, std::vector<std::unique_ptr<Expr>> arguments)
        : Expr(ExprType::Call), callee(std::move(callee)), arguments(std::move(arguments)) {}

    std::unique_ptr<Expr> callee;
    std::vector<std::unique_ptr<Expr>> arguments;
};

enum class StatementType {
    VarDecl,
    Assign,
    CompoundAssign,
    MemberAssign,
    IndexAssign,
    Block,
    If,
    While,
    For,
    Break,
    Continue,
    ClassDefinition,
    Return,
    Yield,
    Expression,
};

struct Statement {
    explicit Statement(StatementType type) : type(type) {}
    virtual ~Statement() = default;

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    StatementType type;
    std::size_t line{1};
    std::size_t column{1};
};

struct VarDeclStatement final : Statement {
    VarDeclStatement(std::vector<std::string> names, std::vector<std::unique_ptr<Expr>> values)
        : Statement(StatementType::VarDecl), names(std::move(names)), values(std::move(values)) {}

    std::vector<std::string> names;
    std::vector<std::unique_ptr<Expr>> values;
};

struct AssignStatement final : Statement {
    AssignStatement(std::vector<std::string> names, std::vector<std::unique_ptr<Expr>> values)
        : Statement(StatementType::Assign), names(std::move(names)), values(std::move(values)) {}

    std::vector<std::string> names;
    std::vector<std::unique_ptr<Expr>> values;
};

struct CompoundAssignStatement final : Statement {
    CompoundAssignStatement(std::unique_ptr<Expr> target, std::string op, std::unique_ptr<Expr> value)
        : Statement(StatementType::CompoundAssign), target(std::move(target)), op(std::move(op)),
          value(std::move(value)) {}

    std::unique_ptr<Expr> target;
    std::string op;
    std::unique_ptr<Expr> value;
};

struct MemberAssignStatement final : Statement {
    MemberAssignStatement(std::unique_ptr<Expr> object, std::string name, std::unique_ptr<Expr> value)
        : Statement(StatementType::MemberAssign), object(std::move(object)), name(std::move(name)),
          value(std::move(value)) {}

    std::unique_ptr<Expr> object;
    std::string name;
    std::unique_ptr<Expr> value;
};

struct IndexAssignStatement final : Statement {
    IndexAssignStatement(std::unique_ptr<Expr> object, std::unique_ptr<Expr> key, std::unique_ptr<Expr> value)
        : Statement(StatementType::IndexAssign), object(std::move(object)), key(std::move(key)),
          value(std::move(value)) {}

    std::unique_ptr<Expr> object;
    std::unique_ptr<Expr> key;
    std::unique_ptr<Expr> value;
};

using StatementList = std::vector<std::unique_ptr<Statement>>;

struct BlockStatement final : Statement {
    explicit BlockStatement(StatementList body) : Statement(StatementType::Block), body(std::move(body)) {}

    StatementList body;
};

struct IfBranch {
    IfBranch(std::unique_ptr<Expr> condition, StatementList body)
        : condition(std::move(condition)), body(std::move(body)) {}

    std::unique_ptr<Expr> condition;
    StatementList body;
};

struct IfStatement final : Statement {
    IfStatement(std::vector<IfBranch> branches, std::optional<StatementList> else_body)
        : Statement(StatementType::If), branches(std::move(branches)), else_body(std::move(else_body)) {}

    std::vector<IfBranch> branches;
    std::optional<StatementList> else_body;
};

struct WhileStatement final : Statement {
    WhileStatement(std::unique_ptr<Expr> condition, StatementList body)
        : Statement(StatementType::While), condition(std::move(condition)), body(std::move(body)) {}

    std::unique_ptr<Expr> condition;
    StatementList body;
};

struct ForStatement final : Statement {
    ForStatement(std::vector<std::string> names, std::unique_ptr<Expr> iterator, StatementList body)
        : Statement(StatementType::For), names(std::move(names)), iterator(std::move(iterator)), body(std::move(body)) {
    }

    std::vector<std::string> names;
    std::unique_ptr<Expr> iterator;
    StatementList body;
};

struct BreakStatement final : Statement {
    BreakStatement() : Statement(StatementType::Break) {}
};

struct ContinueStatement final : Statement {
    ContinueStatement() : Statement(StatementType::Continue) {}
};

struct ClassMethod {
    ClassMethod(std::string name, std::vector<std::string> parameters, bool variadic, StatementList body)
        : name(std::move(name)), parameters(std::move(parameters)), variadic(variadic), body(std::move(body)) {}

    std::string name;
    std::vector<std::string> parameters;
    bool variadic;
    StatementList body;
    std::size_t line{1};
    std::size_t column{1};
};

struct ClassDefinitionStatement final : Statement {
    ClassDefinitionStatement(std::string name, std::optional<std::string> base_name, std::vector<ClassMethod> methods)
        : Statement(StatementType::ClassDefinition), name(std::move(name)), base_name(std::move(base_name)),
          methods(std::move(methods)) {}

    std::string name;
    std::optional<std::string> base_name;
    std::vector<ClassMethod> methods;
};

struct ReturnStatement final : Statement {
    explicit ReturnStatement(std::vector<std::unique_ptr<Expr>> values)
        : Statement(StatementType::Return), values(std::move(values)) {}

    std::vector<std::unique_ptr<Expr>> values;
};

struct YieldStatement final : Statement {
    explicit YieldStatement(std::vector<std::unique_ptr<Expr>> values)
        : Statement(StatementType::Yield), values(std::move(values)) {}

    std::vector<std::unique_ptr<Expr>> values;
};

struct ExpressionStatement final : Statement {
    explicit ExpressionStatement(std::unique_ptr<Expr> expression)
        : Statement(StatementType::Expression), expression(std::move(expression)) {}

    std::unique_ptr<Expr> expression;
};

struct FunctionExpr final : Expr {
    FunctionExpr(std::vector<std::string> parameters, bool variadic, StatementList body)
        : Expr(ExprType::Function), parameters(std::move(parameters)), variadic(variadic), body(std::move(body)) {}

    std::vector<std::string> parameters;
    bool variadic;
    StatementList body;
};

// 表达式使用 Lua 风格的优先级爬升算法；语句等更高层语法仍可使用递归下降。
class Parser {
public:
    explicit Parser(std::string_view source) : tokens(source) {}

    std::unique_ptr<Expr> parse_exp();

    std::unique_ptr<Statement> parse_statement();

    StatementList parse_program();

private:
    std::unique_ptr<Statement> parse_statement_body();

    std::unique_ptr<Statement> parse_statement_body_raw();

    void expect_end(std::string_view construct) const;

    bool is_type(TokenType type) const noexcept { return !tokens.done() && tokens.get().type == type; }

    bool is_key(std::string_view key) const noexcept { return is_type(TokenType::Key) && tokens.get().text == key; }

    bool is_op(std::string_view op) const noexcept {
        return !tokens.done() && tokens.get().type == TokenType::Op && tokens.get().text == op;
    }

    bool take_op(std::string_view op);

    bool is_newline() const noexcept { return is_type(TokenType::Newline); }

    std::size_t consume_statement_separators();

    void consume_newlines();

    bool take_branch_keyword(std::string_view keyword);

    bool is_unary_op() const noexcept;

    [[noreturn]] void expected(std::string_view description) const {
        if (tokens.done()) {
            throw ParseError(tokens.line(), tokens.column(),
                "expected " + std::string(description) + ", reached end of input", true);
        }
        const Token& token = tokens.get();
        throw ParseError(token.line, token.column,
            "expected " + std::string(description) + ", got '" + token.text + "'");
    }

    Token expect_type(TokenType type, std::string_view description);

    void expect_op(std::string_view op);

    std::unique_ptr<Statement> parse_var_decl();

    std::unique_ptr<Statement> parse_assignment_or_expression_statement();

    std::unique_ptr<Statement> parse_block_statement();

    std::vector<std::unique_ptr<Expr>> parse_expression_list();

    IfBranch parse_if_branch();

    StatementList parse_block();

    std::unique_ptr<Statement> parse_if_statement();

    std::unique_ptr<Statement> parse_while_statement();

    std::unique_ptr<Statement> parse_for_statement();

    std::vector<std::string> parse_parameter_list(bool& variadic);

    std::unique_ptr<Statement> parse_function_definition();

    std::unique_ptr<Expr> parse_function_after_keyword();

    std::unique_ptr<Expr> parse_arrow_function_after_parameters(std::vector<std::string> parameters, bool variadic);

    bool is_parenthesized_arrow() const;

    std::unique_ptr<Expr> parse_function_expression();

    ClassMethod parse_class_method();

    std::unique_ptr<Statement> parse_class_definition();

    std::unique_ptr<Statement> parse_return_statement();

    std::unique_ptr<Statement> parse_yield_statement();

    const BinaryPriority* current_binary_priority() const noexcept;

    std::unique_ptr<Expr> parse_subexpr(std::uint8_t limit);

    std::unique_ptr<Expr> parse_priority_primary();

    std::unique_ptr<Expr> parse_primary_atom();

    std::unique_ptr<Expr> parse_object_expression();

    std::unique_ptr<Expr> parse_array_expression();

    std::unique_ptr<Expr> parse_literal();

    TokenStream tokens;
};

} // namespace alang
