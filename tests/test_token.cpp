#include "alang/token.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <limits>
#include <string>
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

static void expect_error(std::string_view source, std::size_t line, std::size_t column, std::string_view message,
    bool incomplete = false) {
    bool rejected = false;
    try {
        TokenStream tokens(source);
        while (!tokens.done()) {
            tokens.next();
        }
    } catch (const ParseError& error) {
        rejected = true;
        assert(error.line() == line);
        assert(error.column() == column);
        assert(error.message().find(message) != std::string::npos);
        assert(error.incomplete() == incomplete);
    }
    assert(rejected);
}

static void test_numeric_literals() {
    const struct {
        std::string_view source;
        std::int64_t value;
    } integers[] = {
        {"0", 0},
        {"00", 0},
        {"0123", 123},
        {"1_234_567", 1234567},
        {"0x0", 0},
        {"0X2A", 42},
        {"0xDeAd_BeEf", 3735928559LL},
        {"0x20_0000_0000_0001", 9007199254740993LL},
        {"0b0", 0},
        {"0B10_1010", 42},
        {"0o0", 0},
        {"0O52", 42},
        {"0o7_7_7", 511},
        {"9223372036854775807", std::numeric_limits<std::int64_t>::max()},
        {"0x7fff_ffff_ffff_ffff", std::numeric_limits<std::int64_t>::max()},
        {"0o777777777777777777777", std::numeric_limits<std::int64_t>::max()},
    };
    for (const auto& item : integers) {
        TokenStream tokens(item.source);
        const Token token = tokens.consume();
        assert(token.type == TokenType::Int);
        assert(token.text == item.source);
        assert(std::get<std::int64_t>(token.value) == item.value);
        assert(tokens.done());
    }
    TokenStream binary_max("0b" + std::string(63, '1'));
    assert(std::get<std::int64_t>(binary_max.get().value) == std::numeric_limits<std::int64_t>::max());

    const struct {
        std::string_view source;
        double value;
    } floats[] = {
        {"0.0", 0.0},
        {"0e0", 0.0},
        {"1e3", 1000.0},
        {"2E+2", 200.0},
        {"2E-2", 0.02},
        {"1_2.5_0e+0_1", 125.0},
        {"9_0e-0_1", 9.0},
        {"00.25E1", 2.5},
        {"1.7976931348623157e308", std::numeric_limits<double>::max()},
        {"2.2250738585072014e-308", std::numeric_limits<double>::min()},
        {"5e-324", std::numeric_limits<double>::denorm_min()},
    };
    for (const auto& item : floats) {
        TokenStream tokens(item.source);
        const Token token = tokens.consume();
        assert(token.type == TokenType::Float);
        assert(token.text == item.source);
        assert(std::get<double>(token.value) == item.value);
        assert(tokens.done());
    }

    const ExpectedToken boundaries[] = {
        {TokenType::Op, "-", 1, 1},
        {TokenType::Int, "0x1e", 1, 2},
        {TokenType::Op, "+", 1, 6},
        {TokenType::Float, "1e-2", 1, 7},
        {TokenType::Op, ".", 1, 11},
        {TokenType::Id, "member", 1, 12},
        {TokenType::Op, ";", 1, 18},
        {TokenType::Float, "1E+2", 1, 19},
        {TokenType::Op, "...", 1, 23},
        {TokenType::Id, "rest", 1, 26},
    };
    TokenStream tokens("-0x1e+1e-2.member;1E+2...rest");
    for (const auto& expected : boundaries) {
        expect_current(tokens, expected);
        tokens.next();
    }
    assert(tokens.done());
}

static void test_invalid_numeric_literals() {
    const struct {
        std::string_view source;
        std::size_t column;
        std::string_view message;
    } invalid[] = {
        {"0x", 3, "base prefix"},
        {"0B", 3, "base prefix"},
        {"0o", 3, "base prefix"},
        {"0x_FF", 3, "base prefix"},
        {"0xG1", 3, "base prefix"},
        {"0x1G", 4, "invalid digit"},
        {"0b12", 4, "invalid digit"},
        {"0o78", 4, "invalid digit"},
        {"1_", 3, "separator"},
        {"1__0", 3, "separator"},
        {"1_.0", 3, "separator"},
        {"1.2_", 5, "separator"},
        {"1.2__3", 5, "separator"},
        {"1_e2", 3, "separator"},
        {"0x1_", 5, "separator"},
        {"0b1_2", 5, "separator"},
        {"1e", 3, "exponent"},
        {"1E+", 4, "exponent"},
        {"1e-", 4, "exponent"},
        {"1e_2", 3, "exponent"},
        {"1e+_2", 4, "exponent"},
        {"1e2e3", 4, "invalid digit"},
        {"1e2_", 5, "separator"},
        {"1e2x", 4, "invalid digit"},
        {"42foo", 3, "invalid digit"},
        {"0x1p2", 4, "invalid digit"},
        {"9223372036854775808", 1, "integer literal is out of range"},
        {"0x8000000000000000", 1, "integer literal is out of range"},
        {"0xffffffffffffffff", 1, "integer literal is out of range"},
        {"0o1000000000000000000000", 1, "integer literal is out of range"},
        {"1e309", 1, "float literal is out of range"},
        {"1e-999", 1, "float literal is out of range"},
    };
    for (const auto& item : invalid) {
        expect_error(item.source, 1, item.column, item.message);
    }
    expect_error("0b1" + std::string(63, '0'), 1, 1, "integer literal is out of range");
    expect_error("# comment\r\n  0b102", 2, 7, "invalid digit");
    expect_error("\r 1e+ ", 2, 5, "exponent");
}

static void test_string_escapes() {
    constexpr char control_value[] = "'\"\\\0\a\b\f\n\r\t\v";
    const struct {
        std::string_view source;
        std::string_view value;
    } strings[] = {
        {R"('')", ""},
        {"''''''", ""},
        {"'''first\nsecond'''", "first\nsecond"},
        {"'''first\r\nsecond\rthird'''", "first\r\nsecond\rthird"},
        {"'''a'b''c'''", "a'b''c"},
        {R"('''a\n\'b''')", "a\n'b"},
        {R"('it\'s')", "it's"},
        {R"('\'\"\\\0\a\b\f\n\r\t\v')", {control_value, sizeof(control_value) - 1}},
        {R"('\x00\x27\x5c\x7f\x80\xfF')", {"\x00\x27\x5c\x7f\x80\xff", 6}},
        {R"('\x4142\01')", {"A42\0"
                            "1",
                               5}},
        {R"('C:\\logs\\')", "C:\\logs\\"},
        {R"('\\\'')", "\\'"},
        {R"('not # a comment')", "not # a comment"},
        {"'中文'", "中文"},
    };
    for (const auto& item : strings) {
        TokenStream tokens(item.source);
        const Token token = tokens.consume();
        assert(token.type == TokenType::String);
        assert(token.text == item.source);
        assert(std::get<std::string>(token.value) == item.value);
        assert(tokens.done());
    }

    TokenStream tokens("'a\\n' 'it\\'s'\r\n0x2a");
    assert(std::get<std::string>(tokens.get().value) == "a\n");
    tokens.next();
    expect_current(tokens, {TokenType::String, R"('it\'s')", 1, 7});
    tokens.next();
    expect_current(tokens, {TokenType::Newline, "\n", 1, 14});
    assert(std::holds_alternative<std::nullptr_t>(tokens.get().value));
    tokens.next();
    expect_current(tokens, {TokenType::Int, "0x2a", 2, 1});
    assert(std::get<std::int64_t>(tokens.get().value) == 42);

    TokenStream multiline("'''first\r\nsecond\rthird\nfourth''' next");
    assert(std::get<std::string>(multiline.get().value) == "first\r\nsecond\rthird\nfourth");
    multiline.next();
    expect_current(multiline, {TokenType::Id, "next", 4, 11});
    multiline.next();
    assert(multiline.done());

    expect_error(R"('\q')", 1, 3, "unsupported string escape");
    expect_error(R"('\u0041')", 1, 3, "unsupported string escape");
    expect_error(R"('\x')", 1, 4, "two hexadecimal digits");
    expect_error(R"('\x1')", 1, 5, "two hexadecimal digits");
    expect_error(R"('\xg0')", 1, 4, "two hexadecimal digits");
    expect_error(R"('\x0g')", 1, 5, "two hexadecimal digits");
    expect_error(R"('\x0_')", 1, 5, "two hexadecimal digits");
    expect_error("'unfinished", 1, 1, "unterminated string", true);
    expect_error("'unfinished\\", 1, 1, "unterminated string", true);
    expect_error("'\\x1", 1, 1, "unterminated string", true);
    expect_error("'line\nnext'", 1, 1, "unterminated string");
    expect_error("'line\\\nnext'", 1, 1, "unterminated string");
    expect_error("'''line\nnext", 1, 1, "unterminated string", true);
    expect_error("'''line\nnext'", 1, 1, "unterminated string", true);
    expect_error("\r\n  '\\q'", 2, 5, "unsupported string escape");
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
        (void)TokenStream(R"('bad\q')");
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

static void test_newlines_inside_delimiters() {
    constexpr std::array<ExpectedToken, 11> continued = {{
        {TokenType::Id, "call", 1, 1},
        {TokenType::Op, "(", 1, 5},
        {TokenType::Id, "a", 2, 3},
        {TokenType::Op, ",", 2, 4},
        {TokenType::Id, "b", 3, 3},
        {TokenType::Op, "[", 3, 4},
        {TokenType::Int, "0", 4, 3},
        {TokenType::Op, "]", 5, 2},
        {TokenType::Op, ")", 6, 1},
        {TokenType::Newline, "\n", 6, 2},
        {TokenType::Id, "next", 7, 1},
    }};
    expect_all("call(\r\n  a, # comment\r\n  b[\n  0\n ]\n)\r\nnext", continued);

    constexpr std::array<ExpectedToken, 17> nested_body = {{
        {TokenType::Id, "f", 1, 1},
        {TokenType::Op, "(", 1, 2},
        {TokenType::Key, "fun", 1, 3},
        {TokenType::Op, "(", 1, 6},
        {TokenType::Op, ")", 1, 7},
        {TokenType::Op, "{", 1, 9},
        {TokenType::Newline, "\n", 1, 10},
        {TokenType::Key, "return", 2, 3},
        {TokenType::Int, "1", 2, 10},
        {TokenType::Newline, "\n", 2, 11},
        {TokenType::Key, "return", 3, 3},
        {TokenType::Int, "2", 3, 10},
        {TokenType::Newline, "\n", 3, 11},
        {TokenType::Op, "}", 4, 1},
        {TokenType::Op, ")", 4, 2},
        {TokenType::Newline, "\n", 4, 3},
        {TokenType::Id, "next", 5, 1},
    }};
    expect_all("f(fun() {\n  return 1\n  return 2\n})\nnext", nested_body);
}

static void test_all_operators() {
    constexpr std::string_view expected[] = {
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
    constexpr std::string_view source = "... <<= >>= //= **= ??= &&= ||= ::= == != <= >= && || ++ -- += -= "
                                        "*= /= %= ~= -> => :: << >> &= |= ?? ?. ** // + - * / % = < > ! "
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
    test_numeric_literals();
    test_invalid_numeric_literals();
    test_string_escapes();
    test_strings_and_comments();
    test_newlines();
    test_newlines_inside_delimiters();
    test_all_operators();
    test_ambiguity_and_errors();
    return 0;
}
