#include "alang/token.h"

namespace alang {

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
    skip_layout();
    if (at_end()) {
        return false;
    }

    const std::size_t start_offset = offset;
    const std::size_t start_line = line_number;
    const std::size_t start_column = column_number;

    if (is_newline(peek_char())) {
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
                    throw ParseError(start_line, start_column, "unterminated string literal", at_end());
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
                    throw ParseError(start_line, start_column, "unterminated string literal", true);
                }
                // 转义扩展点：以后在这里增加 \\n、\\t、\\\\ 等分支。
                if (peek_char() == '\'') {
                    read_char();
                    state = ScanState::StringBody;
                } else {
                    throw ParseError(line_number, column_number, "unsupported string escape");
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
    output = {type, std::move(text), start_line, start_column};
    return true;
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
