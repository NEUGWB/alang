#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace alang {

inline constexpr std::string_view KEYWORDS[] = {
    "and",
    "break",
    "class",
    "const",
    "continue",
    "else",
    "elseif",
    "extends",
    "false",
    "fn",
    "for",
    "fun",
    "if",
    "in",
    "let",
    "new",
    "not",
    "null",
    "or",
    "return",
    "true",
    "var",
    "while",
    "yield",
};

// 这些词按标识符规则扫描，但最终生成 Op，供表达式解析器统一处理。
inline constexpr std::string_view KEYWORD_OPERATORS[] = {
    "and",
    "is",
    "or",
};

inline constexpr std::string_view OPERATORS[] = {
    "...",
    "<<=",
    ">>=",
    "//=",
    "**=",
    "??=",
    "&&=",
    "||=",
    "::=",
    "==",
    "!=",
    "<=",
    ">=",
    "&&",
    "||",
    "++",
    "--",
    "+=",
    "-=",
    "*=",
    "/=",
    "%=",
    "~=",
    "->",
    "=>",
    "::",
    "<<",
    ">>",
    "&=",
    "|=",
    "??",
    "?.",
    "**",
    "//",
    "+",
    "-",
    "*",
    "/",
    "%",
    "=",
    "<",
    ">",
    "!",
    "&",
    "|",
    "~",
    "?",
    ":",
    ".",
    ",",
    ";",
    "(",
    ")",
    "[",
    "]",
    "{",
    "}",
    "@",
};

inline constexpr std::string_view OPERATOR_CHARS = "+-*/%=<>!&|~?:.,;()[]{}@";

enum class TokenType {
    Id,
    Key,
    Op,
    Int,
    Float,
    String,
    Newline,
};

inline const char* token_type_name(TokenType type) noexcept {
    switch (type) {
        case TokenType::Id:
            return "id";
        case TokenType::Key:
            return "key";
        case TokenType::Op:
            return "op";
        case TokenType::Int:
            return "int";
        case TokenType::Float:
            return "float";
        case TokenType::String:
            return "string";
        case TokenType::Newline:
            return "newline";
    }
    return "unknown";
}

using LiteralValue = std::variant<std::nullptr_t, bool, std::int64_t, double, std::string>;

struct Token {
    TokenType type;
    std::string text;
    std::size_t line;
    std::size_t column;
    // Decoded numeric/string literal; text retains the original source spelling.
    LiteralValue value{nullptr};
};

class ParseError : public std::runtime_error {
public:
    ParseError(std::size_t line, std::size_t column, std::string message, bool incomplete = false)
        : std::runtime_error(make_message({}, line, column, message)), line_number(line), column_number(column),
          detail(std::move(message)), incomplete_input(incomplete) {}

    ParseError(std::string_view source, std::size_t line, std::size_t column, std::string message,
        bool incomplete = false)
        : std::runtime_error(make_message(source, line, column, message)), line_number(line), column_number(column),
          detail(std::move(message)), incomplete_input(incomplete) {}

    std::size_t line() const noexcept { return line_number; }
    std::size_t column() const noexcept { return column_number; }
    const std::string& message() const noexcept { return detail; }

    bool incomplete() const noexcept { return incomplete_input; }

private:
    static std::string make_message(std::string_view source, std::size_t line, std::size_t column,
        const std::string& message) {
        const std::string prefix = source.empty() ? std::string{} : std::string(source) + ":";
        return prefix + "line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + message;
    }

    std::size_t line_number;
    std::size_t column_number;
    std::string detail;
    bool incomplete_input;
};

// 惰性 Token 流：内存中始终只保留当前 Token。
// get()     读取当前 Token，不推进。
// next()    推进到下一个 Token。
// consume() 返回当前 Token，并推进到下一个 Token。
class TokenStream {
public:
    explicit TokenStream(std::string_view source) : source(source) { next(); }

    bool done() const noexcept { return !has_current; }

    std::size_t line() const noexcept { return done() ? line_number : current.line; }

    std::size_t column() const noexcept { return done() ? column_number : current.column; }

    const Token& get() const;

    void next();

    Token consume();

private:
    enum class ScanState {
        Start,
        Identifier,
        Done,
    };

    enum class LayoutState {
        Start,
        Whitespace,
        Comment,
        Done,
    };

    char peek_char(std::size_t lookahead = 0) const noexcept {
        const std::size_t index = offset + lookahead;
        return index < source.size() ? source[index] : '\0';
    }

    bool at_end() const noexcept { return offset >= source.size(); }

    char read_char() noexcept;

    static bool is_horizontal_space(char ch) noexcept { return ch == ' ' || ch == '\t'; }

    static bool is_newline(char ch) noexcept { return ch == '\r' || ch == '\n'; }

    static bool is_letter(char ch) noexcept { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); }

    static bool is_digit(char ch) noexcept { return ch >= '0' && ch <= '9'; }

    static bool is_identifier_start(char ch) noexcept { return is_letter(ch) || ch == '_'; }

    static bool is_identifier_body(char ch) noexcept { return is_identifier_start(ch) || is_digit(ch); }

    static bool is_operator_char(char ch) noexcept { return OPERATOR_CHARS.find(ch) != std::string_view::npos; }

    static bool is_keyword(std::string_view text) noexcept;

    static bool is_keyword_operator(std::string_view text) noexcept;

    void skip_layout();

    bool read_next(Token& output);

    LiteralValue read_number(TokenType& type);

    std::string read_string();

    void read_operator();

    std::string source;
    // Newlines separate statements inside braces, even when a call surrounds a function body.
    std::string open_delimiters;
    std::size_t offset = 0;
    std::size_t line_number = 1;
    std::size_t column_number = 1;
    Token current{TokenType::Op, "", 0, 0};
    bool has_current = false;
};

} // namespace alang
