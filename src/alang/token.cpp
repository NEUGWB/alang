#include "alang/token.h"

#include <charconv>

namespace alang {
namespace {

struct StringEscape {
    char code;
    char value;
};

constexpr StringEscape STRING_ESCAPES[] = {
    {'\'', '\''},
    {'"', '"'},
    {'\\', '\\'},
    {'0', '\0'},
    {'a', '\a'},
    {'b', '\b'},
    {'f', '\f'},
    {'n', '\n'},
    {'r', '\r'},
    {'t', '\t'},
    {'v', '\v'},
};

int digit_value(char ch) noexcept {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

bool is_digit_in_base(char ch, int base) noexcept {
    const int digit = digit_value(ch);
    return digit >= 0 && digit < base;
}

} // namespace

const Token& TokenStream::get() const {
    if (done()) {
        throw std::out_of_range("token generator is exhausted");
    }
    return current;
}

void TokenStream::next() { has_current = read_next(current); }

Token TokenStream::consume() {
    Token token = get();
    next();
    return token;
}

char TokenStream::read_char() noexcept {
    if (at_end()) {
        return '\0';
    }

    const char ch = source[offset++];
    if (ch == '\n') {
        ++line_number;
        column_number = 1;
    } else {
        ++column_number;
    }
    return ch;
}

bool TokenStream::is_keyword(std::string_view text) noexcept {
    for (const std::string_view keyword : KEYWORDS) {
        if (text == keyword) {
            return true;
        }
    }
    return false;
}

bool TokenStream::is_keyword_operator(std::string_view text) noexcept {
    for (const std::string_view op : KEYWORD_OPERATORS) {
        if (text == op) {
            return true;
        }
    }
    return false;
}

void TokenStream::skip_layout() {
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

bool TokenStream::read_next(Token& output) {
    // A newline inside parentheses or brackets is ordinary whitespace. The
    // innermost brace restores statement separators for function/block bodies.
    for (;;) {
        skip_layout();
        if (at_end()) {
            return false;
        }
        if (!is_newline(peek_char())) {
            break;
        }

        const std::size_t start_line = line_number;
        const std::size_t start_column = column_number;
        if (peek_char() == '\r') {
            read_char();
            if (peek_char() == '\n') {
                read_char();
            } else {
                ++line_number;
                column_number = 1;
            }
        } else {
            read_char();
        }
        if (open_delimiters.empty() || open_delimiters.back() == '{') {
            output = {TokenType::Newline, "\n", start_line, start_column};
            return true;
        }
    }

    const std::size_t start_offset = offset;
    const std::size_t start_line = line_number;
    const std::size_t start_column = column_number;

    ScanState state = ScanState::Start;
    TokenType type = TokenType::Op;
    LiteralValue value{nullptr};

    while (state != ScanState::Done) {
        switch (state) {
            case ScanState::Start:
                if (is_identifier_start(peek_char())) {
                    read_char();
                    type = TokenType::Id;
                    state = ScanState::Identifier;
                } else if (is_digit(peek_char())) {
                    value = read_number(type);
                    state = ScanState::Done;
                } else if (peek_char() == '\'') {
                    type = TokenType::String;
                    value = read_string();
                    state = ScanState::Done;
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

            case ScanState::Done:
                break;
        }
    }

    std::string text = source.substr(start_offset, offset - start_offset);
    if (type == TokenType::Id) {
        if (is_keyword_operator(text)) {
            type = TokenType::Op;
        } else if (is_keyword(text)) {
            type = TokenType::Key;
        }
    }
    if (type == TokenType::Op && text.size() == 1) {
        const char delimiter = text.front();
        if (delimiter == '(' || delimiter == '[' || delimiter == '{') {
            open_delimiters.push_back(delimiter);
        } else if (!open_delimiters.empty() &&
                   ((delimiter == ')' && open_delimiters.back() == '(') ||
                       (delimiter == ']' && open_delimiters.back() == '[') ||
                       (delimiter == '}' && open_delimiters.back() == '{'))) {
            open_delimiters.pop_back();
        }
    }
    output = {type, std::move(text), start_line, start_column, std::move(value)};
    return true;
}

LiteralValue TokenStream::read_number(TokenType& type) {
    enum class State {
        LeadingZero,
        Integer,
        RadixStart,
        RadixInteger,
        Fraction,
        ExponentStart,
        ExponentSign,
        Exponent,
        Separator,
        Done,
    };

    const std::size_t start_line = line_number;
    const std::size_t start_column = column_number;
    std::string digits(1, read_char());
    State state = digits.front() == '0' ? State::LeadingZero : State::Integer;
    State after_separator = State::Integer;
    int base = 10;
    type = TokenType::Int;

    while (state != State::Done) {
        const char ch = peek_char();
        switch (state) {
            case State::LeadingZero:
                if (ch == 'x' || ch == 'X') {
                    base = 16;
                } else if (ch == 'o' || ch == 'O') {
                    base = 8;
                } else if (ch == 'b' || ch == 'B') {
                    base = 2;
                }
                if (base != 10) {
                    read_char();
                    digits.clear();
                    state = State::RadixStart;
                } else {
                    state = State::Integer;
                }
                break;

            case State::RadixStart:
                if (!is_digit_in_base(ch, base)) {
                    throw ParseError(line_number, column_number, "expected digit after integer base prefix");
                }
                digits.push_back(read_char());
                state = State::RadixInteger;
                break;

            case State::Integer:
            case State::RadixInteger:
            case State::Fraction:
            case State::Exponent:
                if (is_digit_in_base(ch, base)) {
                    digits.push_back(read_char());
                } else if (ch == '_') {
                    read_char();
                    after_separator = state;
                    state = State::Separator;
                } else if (state == State::Integer && ch == '.' && is_digit(peek_char(1))) {
                    digits.push_back(read_char());
                    type = TokenType::Float;
                    state = State::Fraction;
                } else if ((state == State::Integer || state == State::Fraction) && (ch == 'e' || ch == 'E')) {
                    digits.push_back(read_char());
                    type = TokenType::Float;
                    state = State::ExponentStart;
                } else if (is_identifier_body(ch)) {
                    throw ParseError(line_number, column_number, "invalid digit or suffix in numeric literal");
                } else {
                    state = State::Done;
                }
                break;

            case State::ExponentStart:
            case State::ExponentSign:
                if (state == State::ExponentStart && (ch == '+' || ch == '-')) {
                    digits.push_back(read_char());
                    state = State::ExponentSign;
                } else if (is_digit(ch)) {
                    digits.push_back(read_char());
                    state = State::Exponent;
                } else {
                    throw ParseError(line_number, column_number, "expected digit in numeric exponent");
                }
                break;

            case State::Separator:
                if (!is_digit_in_base(ch, base)) {
                    throw ParseError(line_number, column_number, "expected digit after numeric separator '_'");
                }
                digits.push_back(read_char());
                state = after_separator;
                break;

            case State::Done:
                break;
        }
    }

    // Locale-independent conversion; the scanner has already validated the spelling.
    const char* begin = digits.data();
    const char* end = begin + digits.size();
    if (type == TokenType::Int) {
        std::int64_t value = 0;
        const auto result = std::from_chars(begin, end, value, base);
        if (result.ec != std::errc{} || result.ptr != end) {
            throw ParseError(start_line, start_column, "integer literal is out of range");
        }
        return value;
    }
    double value = 0;
    const auto result = std::from_chars(begin, end, value, std::chars_format::general);
    if (result.ec != std::errc{} || result.ptr != end) {
        throw ParseError(start_line, start_column, "float literal is out of range");
    }
    return value;
}

std::string TokenStream::read_string() {
    enum class State {
        Body,
        Escape,
        Hex,
    };

    const std::size_t start_line = line_number;
    const std::size_t start_column = column_number;
    const bool multiline = peek_char(1) == '\'' && peek_char(2) == '\'';
    const int quote_count = multiline ? 3 : 1;
    for (int i = 0; i < quote_count; ++i) {
        read_char();
    }
    State state = State::Body;
    std::string value;
    unsigned hex_value = 0;
    unsigned hex_digits = 0;

    for (;;) {
        if (at_end() || (!multiline && is_newline(peek_char()))) {
            throw ParseError(start_line, start_column, "unterminated string literal", at_end());
        }
        const char ch = peek_char();
        switch (state) {
            case State::Body:
                if (multiline && ch == '\'' && peek_char(1) == '\'' && peek_char(2) == '\'') {
                    for (int i = 0; i < 3; ++i) {
                        read_char();
                    }
                    return value;
                }
                read_char();
                if (!multiline && ch == '\'') {
                    return value;
                }
                if (ch == '\\') {
                    state = State::Escape;
                } else {
                    value.push_back(ch);
                    if (ch == '\r' && peek_char() != '\n') {
                        ++line_number;
                        column_number = 1;
                    }
                }
                break;

            case State::Escape:
                if (ch == 'x') {
                    read_char();
                    hex_value = 0;
                    hex_digits = 0;
                    state = State::Hex;
                    break;
                }
                for (const StringEscape& escape : STRING_ESCAPES) {
                    if (ch == escape.code) {
                        read_char();
                        value.push_back(escape.value);
                        state = State::Body;
                        break;
                    }
                }
                if (state == State::Escape) {
                    throw ParseError(line_number, column_number, "unsupported string escape");
                }
                break;

            case State::Hex: {
                const int digit = digit_value(ch);
                if (digit < 0) {
                    throw ParseError(line_number, column_number, "expected two hexadecimal digits after '\\x'");
                }
                read_char();
                hex_value = hex_value * 16 + static_cast<unsigned>(digit);
                if (++hex_digits == 2) {
                    value.push_back(static_cast<char>(hex_value));
                    state = State::Body;
                }
                break;
            }
        }
    }
}

void TokenStream::read_operator() {
    const std::size_t start_line = line_number;
    const std::size_t start_column = column_number;

    if (!is_operator_char(peek_char())) {
        throw ParseError(start_line, start_column, "unexpected character '" + std::string(1, peek_char()) + "'");
    }

    std::string_view matched;
    const std::string_view remaining(source.data() + offset, source.size() - offset);
    for (const std::string_view op : OPERATORS) {
        if (op.size() > matched.size() && remaining.size() >= op.size() && remaining.substr(0, op.size()) == op) {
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

} // namespace alang
