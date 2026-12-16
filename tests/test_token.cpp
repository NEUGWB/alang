#include "alang/token.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <string_view>

using namespace alang;

struct ExpectedToken {
    TokenType type;
    std::string_view text;
    std::size_t line;
    std::size_t column;
};

static void expect_current(TokenStream& tokens, const ExpectedToken& expected) {
    assert(!tokens.done());
    const Token& token = tokens.get();
    assert(token.type == expected.type);
    assert(token.text == expected.text);
    assert(token.line == expected.line);
    assert(token.column == expected.column);
}

template <std::size_t Size>
static void expect_all(std::string_view source, const std::array<ExpectedToken, Size>& expected) {
    TokenStream tokens(source);
    for (const ExpectedToken& item : expected) {
        expect_current(tokens, item);
        tokens.next();
    }
    assert(tokens.done());
}

static void test_generator_and_identifiers() {
    constexpr std::string_view source = "fn ready ? (value_1) { let result = value_1>=empty ! ; return result; }";
    constexpr std::array<ExpectedToken, 19> expected = {{
        {TokenType::Key, "fn", 1, 1},
        {TokenType::Id, "ready", 1, 4},
        {TokenType::Op, "?", 1, 10},
        {TokenType::Op, "(", 1, 12},
        {TokenType::Id, "value_1", 1, 13},
        {TokenType::Op, ")", 1, 20},
        {TokenType::Op, "{", 1, 22},
        {TokenType::Key, "let", 1, 24},
        {TokenType::Id, "result", 1, 28},
        {TokenType::Op, "=", 1, 35},
        {TokenType::Id, "value_1", 1, 37},
        {TokenType::Op, ">=", 1, 44},
        {TokenType::Id, "empty", 1, 46},
        {TokenType::Op, "!", 1, 52},
        {TokenType::Op, ";", 1, 54},
        {TokenType::Key, "return", 1, 56},
        {TokenType::Id, "result", 1, 63},
        {TokenType::Op, ";", 1, 69},
        {TokenType::Op, "}", 1, 71},
    }};

    TokenStream tokens(source);

    // get() 不推进，连续读取仍然是同一个 Token。
    expect_current(tokens, expected[0]);
    expect_current(tokens, expected[0]);
    tokens.next();
    expect_current(tokens, expected[1]);

    // consume() 是 get() + next()。
    const Token consumed = tokens.consume();
    assert(consumed.text == "ready");

    for (std::size_t i = 2; i < expected.size(); ++i) {
        expect_current(tokens, expected[i]);
        const Token token = tokens.consume();
        std::printf("%-6s %-12s @ %zu:%zu\n", token_type_name(token.type), token.text.c_str(), token.line,
            token.column);
    }
    assert(tokens.done());
}

static void test_keyword_operators() {
    constexpr std::array<ExpectedToken, 6> expected = {{
        {TokenType::Op, "and", 1, 1},
        {TokenType::Op, "is", 1, 5},
        {TokenType::Op, "or", 1, 8},
        {TokenType::Key, "not", 1, 11},
        {TokenType::Key, "true", 1, 15},
        {TokenType::Id, "value", 1, 20},
    }};
    expect_all("and is or not true value", expected);

    constexpr std::array<ExpectedToken, 10> statement_keywords = {{
        {TokenType::Id, "print", 1, 1},
        {TokenType::Id, "value", 1, 7},
        {TokenType::Key, "if", 1, 13},
        {TokenType::Key, "elseif", 1, 16},
        {TokenType::Key, "else", 1, 23},
        {TokenType::Key, "fun", 1, 28},
        {TokenType::Key, "extends", 1, 32},
        {TokenType::Key, "yield", 1, 40},
        {TokenType::Key, "for", 1, 46},
        {TokenType::Key, "in", 1, 50},
    }};
    expect_all("print value if elseif else fun extends yield for in", statement_keywords);
}

static void test_numbers() {
    constexpr std::string_view source = "0 42 1_000 12.34 1_234.56 0.1_234 7. 8, end";
    constexpr std::array<ExpectedToken, 11> expected = {{
        {TokenType::Int, "0", 1, 1},
        {TokenType::Int, "42", 1, 3},
        {TokenType::Int, "1_000", 1, 6},
        {TokenType::Float, "12.34", 1, 12},
        {TokenType::Float, "1_234.56", 1, 18},
        {TokenType::Float, "0.1_234", 1, 27},
        {TokenType::Int, "7", 1, 35},
        {TokenType::Op, ".", 1, 36},
        {TokenType::Int, "8", 1, 38},
        {TokenType::Op, ",", 1, 39},
        {TokenType::Id, "end", 1, 41},
    }};
    expect_all(source, expected);

    // 第二个小数点不属于前一个浮点 Token。
    constexpr std::array<ExpectedToken, 3> two_dots = {{
        {TokenType::Float, "1.2", 1, 1},
        {TokenType::Op, ".", 1, 4},
        {TokenType::Int, "3", 1, 5},
    }};
    expect_all("1.2.3", two_dots);
}

static void test_strings_and_comments() {
    constexpr std::string_view source = "'hello' 'it\\'s' # comment until line end\n'next' # final comment";
    constexpr std::array<ExpectedToken, 4> expected = {{
        {TokenType::String, "'hello'", 1, 1},
        {TokenType::String, "'it\\'s'", 1, 9},
        {TokenType::Newline, "\n", 1, 41},
        {TokenType::String, "'next'", 2, 1},
    }};
    expect_all(source, expected);

    bool unsupported_escape = false;
    try {
        (void)TokenStream(R"('bad\n')");
    } catch (const ParseError& error) {
        unsupported_escape = error.line() == 1 && error.column() == 6;
    }
    assert(unsupported_escape);

    bool unterminated = false;
    try {
        (void)TokenStream("'unfinished");
    } catch (const ParseError& error) {
        unterminated = error.line() == 1 && error.column() == 1;
    }
    assert(unterminated);
}

static void test_newlines() {
    constexpr std::array<ExpectedToken, 6> expected = {{
        {TokenType::Id, "a", 1, 1},
        {TokenType::Newline, "\n", 1, 2},
        {TokenType::Id, "b", 2, 1},
        {TokenType::Newline, "\n", 2, 2},
        {TokenType::Newline, "\n", 3, 1},
        {TokenType::Id, "c", 4, 1},
    }};
    expect_all("a\r\nb\n\nc", expected);
}

static void test_all_operators() {
    constexpr std::array<std::string_view, 56> expected = {{
        "...",
        "<<=",
        ">>=",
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
    }};
    constexpr std::string_view source = "... <<= >>= **= ??= &&= ||= ::= == != <= >= && || ++ -- += -= "
                                        "*= /= %= -> => :: << >> &= |= ?? ?. ** // + - * / % = < > ! "
                                        "& | ~ ? : . , ; ( ) [ ] { } @";

    TokenStream tokens(source);
    for (const std::string_view op : expected) {
        assert(!tokens.done());
        const Token token = tokens.consume();
        assert(token.type == TokenType::Op);
        assert(token.text == op);
    }
    assert(tokens.done());
}

static void test_ambiguity_and_errors() {
    TokenStream tokens("left!=right check ! ( ) cond?yes:no # ignored\n_ok2");
    constexpr std::array<std::string_view, 14> expected = {{
        "left",
        "!=",
        "right",
        "check",
        "!",
        "(",
        ")",
        "cond",
        "?",
        "yes",
        ":",
        "no",
        "\n",
        "_ok2",
    }};

    std::size_t count = 0;
    while (!tokens.done()) {
        assert(count < expected.size());
        assert(tokens.consume().text == expected[count]);
        ++count;
    }
    assert(count == expected.size());

    bool invalid_character = false;
    try {
        (void)TokenStream("$name");
    } catch (const ParseError& error) {
        invalid_character = error.line() == 1 && error.column() == 1;
    }
    assert(invalid_character);

    // 最长合法前缀：复合运算符保持完整，独立标点无需空格分隔。
    TokenStream adjacent("()>=).");
    constexpr std::array<std::string_view, 5> adjacent_expected = {{
        "(",
        ")",
        ">=",
        ")",
        ".",
    }};
    for (const std::string_view expected_token : adjacent_expected) {
        assert(adjacent.consume().text == expected_token);
    }
    assert(adjacent.done());
}

int main() {
    test_generator_and_identifiers();
    test_keyword_operators();
    test_numbers();
    test_strings_and_comments();
    test_newlines();
    test_all_operators();
    test_ambiguity_and_errors();
    return 0;
}
