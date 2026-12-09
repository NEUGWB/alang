#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace alang {

inline constexpr std::string_view KEYWORDS[] = {
    "and", "break", "class", "const", "continue", "debugprint",
    "else", "elseif", "false", "fn", "for", "fun", "if",
    "let", "new", "not", "null", "or",
    "return", "true", "var", "while", "yield",
};

// 这些词按标识符规则扫描，但最终生成 Op，供表达式解析器统一处理。
inline constexpr std::string_view KEYWORD_OPERATORS[] = {
    "and", "or",
};

inline constexpr std::string_view OPERATORS[] = {
    "...", "<<=", ">>=", "**=", "??=", "&&=", "||=", "::=",
    "==", "!=", "<=", ">=", "&&", "||", "++", "--", "+=", "-=",
    "*=", "/=", "%=", "->", "=>", "::", "<<", ">>", "&=", "|=",
    "??", "?.", "**", "..", "//", "+", "-", "*", "/", "%", "=",
    "<", ">", "!", "&", "|", "~", "?", ":", ".", ",", ";",
    "(", ")", "[", "]", "{", "}", "@",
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
        case TokenType::Id:  return "id";
        case TokenType::Key: return "key";
        case TokenType::Op:  return "op";
        case TokenType::Int: return "int";
        case TokenType::Float: return "float";
        case TokenType::String: return "string";
        case TokenType::Newline: return "newline";
    }
    return "unknown";
}

struct Token {
    TokenType type;
    std::string text;
    std::size_t line;
    std::size_t column;
};

class ParseError : public std::runtime_error {
public:
    ParseError(std::size_t line, std::size_t column, std::string message)
        : std::runtime_error(make_message(line, column, message)),
          line_(line),
          column_(column) {}

    std::size_t line() const noexcept { return line_; }
    std::size_t column() const noexcept { return column_; }

private:
    static std::string make_message(
        std::size_t line,
        std::size_t column,
        const std::string& message) {
        return "line " + std::to_string(line) + ", column " +
               std::to_string(column) + ": " + message;
    }

    std::size_t line_;
    std::size_t column_;
};

// 惰性 Token 流：内存中始终只保留当前 Token。
// get()     读取当前 Token，不推进。
// next()    推进到下一个 Token。
// consume() 返回当前 Token，并推进到下一个 Token。
class TokenStream {
public:
    explicit TokenStream(std::string_view source) : source_(source) {
        next();
    }

    bool done() const noexcept {
        return !has_current_;
    }

    std::size_t line() const noexcept {
        return done() ? line_ : current_.line;
    }

    std::size_t column() const noexcept {
        return done() ? column_ : current_.column;
    }

    const Token& get() const {
        if (done()) {
            throw std::out_of_range("token generator is exhausted");
        }
        return current_;
    }

    void next() {
        has_current_ = read_next(current_);
    }

    Token consume() {
        Token token = get();
        next();
        return token;
    }

private:
    enum class ScanState {
        Start,
        Identifier,
        Integer,
        IntegerSeparator,
        Fraction,
        FractionSeparator,
        StringBody,
        StringEscape,
        Done,
    };

    enum class LayoutState {
        Start,
        Whitespace,
        Comment,
        Done,
    };

    char peek_char(std::size_t lookahead = 0) const noexcept {
        const std::size_t index = offset_ + lookahead;
        return index < source_.size() ? source_[index] : '\0';
    }

    bool at_end() const noexcept {
        return offset_ >= source_.size();
    }

    char read_char() noexcept {
        if (at_end()) {
            return '\0';
        }

        const char ch = source_[offset_++];
        if (ch == '\n') {
            ++line_;
            column_ = 1;
        } else {
            ++column_;
        }
        return ch;
    }

    static bool is_horizontal_space(char ch) noexcept {
        return ch == ' ' || ch == '\t';
    }

    static bool is_newline(char ch) noexcept {
        return ch == '\r' || ch == '\n';
    }

    static bool is_letter(char ch) noexcept {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
    }

    static bool is_digit(char ch) noexcept {
        return ch >= '0' && ch <= '9';
    }

    static bool is_identifier_start(char ch) noexcept {
        return is_letter(ch) || ch == '_';
    }

    static bool is_identifier_body(char ch) noexcept {
        return is_identifier_start(ch) || is_digit(ch);
    }

    static bool is_operator_char(char ch) noexcept {
        return OPERATOR_CHARS.find(ch) != std::string_view::npos;
    }

    static bool is_keyword(std::string_view text) noexcept {
        for (const std::string_view keyword : KEYWORDS) {
            if (text == keyword) {
                return true;
            }
        }
        return false;
    }

    static bool is_keyword_operator(std::string_view text) noexcept {
        for (const std::string_view op : KEYWORD_OPERATORS) {
            if (text == op) {
                return true;
            }
        }
        return false;
    }

    void skip_layout() {
        LayoutState state = LayoutState::Start;

        while (state != LayoutState::Done) {
            switch (state) {
                case LayoutState::Start:
                    if (is_horizontal_space(peek_char())) {
                        read_char();
                        state = LayoutState::Whitespace;
                    } else if (peek_char() == '#') {
                        read_char();
                        state = LayoutState::Comment;
                    } else {
                        state = LayoutState::Done;
                    }
                    break;

                case LayoutState::Whitespace:
                    if (is_horizontal_space(peek_char())) {
                        read_char();
                    } else {
                        state = LayoutState::Start;
                    }
                    break;

                case LayoutState::Comment:
                    if (at_end()) {
                        state = LayoutState::Done;
                    } else if (is_newline(peek_char())) {
                        state = LayoutState::Done;
                    } else {
                        read_char();
                    }
                    break;

                case LayoutState::Done:
                    break;
            }
        }
    }

    bool read_next(Token& output) {
        skip_layout();
        if (at_end()) {
            return false;
        }

        const std::size_t start_offset = offset_;
        const std::size_t start_line = line_;
        const std::size_t start_column = column_;

        if (is_newline(peek_char())) {
            if (peek_char() == '\r') {
                read_char();
                if (peek_char() == '\n') {
                    read_char();
                } else {
                    ++line_;
                    column_ = 1;
                }
            } else {
                read_char();
            }
            output = {TokenType::Newline, "\n", start_line, start_column};
            return true;
        }

        ScanState state = ScanState::Start;
        TokenType type = TokenType::Op;

        while (state != ScanState::Done) {
            switch (state) {
                case ScanState::Start:
                    if (is_identifier_start(peek_char())) {
                        read_char();
                        type = TokenType::Id;
                        state = ScanState::Identifier;
                    } else if (is_digit(peek_char())) {
                        read_char();
                        type = TokenType::Int;
                        state = ScanState::Integer;
                    } else if (peek_char() == '\'') {
                        read_char();
                        type = TokenType::String;
                        state = ScanState::StringBody;
                    } else {
                        read_operator();
                        state = ScanState::Done;
                    }
                    break;

                case ScanState::Identifier:
                    if (is_identifier_body(peek_char())) {
                        read_char();
                    } else {
                        state = ScanState::Done;
                    }
                    break;

                case ScanState::Integer:
                    if (is_digit(peek_char())) {
                        read_char();
                    } else if (peek_char() == '_' && is_digit(peek_char(1))) {
                        read_char();
                        state = ScanState::IntegerSeparator;
                    } else if (peek_char() == '.' && is_digit(peek_char(1))) {
                        read_char();
                        type = TokenType::Float;
                        state = ScanState::FractionSeparator;
                    } else {
                        state = ScanState::Done;
                    }
                    break;

                case ScanState::IntegerSeparator:
                    // 进入此状态前已经确认下划线后面是数字。
                    read_char();
                    state = ScanState::Integer;
                    break;

                case ScanState::Fraction:
                    if (is_digit(peek_char())) {
                        read_char();
                    } else if (peek_char() == '_' && is_digit(peek_char(1))) {
                        read_char();
                        state = ScanState::FractionSeparator;
                    } else {
                        state = ScanState::Done;
                    }
                    break;

                case ScanState::FractionSeparator:
                    // 小数点或下划线后必须立刻读取一个数字，因此数字始终是结尾。
                    read_char();
                    state = ScanState::Fraction;
                    break;

                case ScanState::StringBody: {
                    if (at_end() || peek_char() == '\n' || peek_char() == '\r') {
                        throw ParseError(start_line, start_column, "unterminated string literal");
                    }
                    const char ch = read_char();
                    if (ch == '\'') {
                        state = ScanState::Done;
                    } else if (ch == '\\') {
                        state = ScanState::StringEscape;
                    }
                    break;
                }

                case ScanState::StringEscape:
                    if (at_end()) {
                        throw ParseError(start_line, start_column, "unterminated string literal");
                    }
                    // 转义扩展点：以后在这里增加 \\n、\\t、\\\\ 等分支。
                    if (peek_char() == '\'') {
                        read_char();
                        state = ScanState::StringBody;
                    } else {
                        throw ParseError(line_, column_, "unsupported string escape");
                    }
                    break;

                case ScanState::Done:
                    break;
            }
        }

        std::string text = source_.substr(start_offset, offset_ - start_offset);
        if (type == TokenType::Id) {
            if (is_keyword_operator(text)) {
                type = TokenType::Op;
            } else if (is_keyword(text)) {
                type = TokenType::Key;
            }
        }
        output = {type, std::move(text), start_line, start_column};
        return true;
    }

    void read_operator() {
        const std::size_t start_line = line_;
        const std::size_t start_column = column_;

        if (!is_operator_char(peek_char())) {
            throw ParseError(
                start_line,
                start_column,
                "unexpected character '" + std::string(1, peek_char()) + "'");
        }

        std::string_view matched;
        const std::string_view remaining(source_.data() + offset_, source_.size() - offset_);
        for (const std::string_view op : OPERATORS) {
            if (op.size() > matched.size() &&
                remaining.size() >= op.size() &&
                remaining.substr(0, op.size()) == op) {
                matched = op;
            }
        }
        if (matched.empty()) {
            throw ParseError(start_line, start_column, "invalid operator");
        }
        for (std::size_t i = 0; i < matched.size(); ++i) {
            read_char();
        }
    }

    std::string source_;
    std::size_t offset_ = 0;
    std::size_t line_ = 1;
    std::size_t column_ = 1;
    Token current_{TokenType::Op, "", 0, 0};
    bool has_current_ = false;
};

} // namespace alang
