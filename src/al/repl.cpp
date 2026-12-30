#include "al/repl.h"

#include "alang/compiler.h"
#include "alang/vm.h"
#include "stdlib/stdlib.h"

#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace alang::cli {
namespace {

enum class ReadResult {
    Line,
    End,
    Error,
};

enum class InputKind {
    Empty,
    Expression,
    Statements,
    Incomplete,
    Error,
};

struct ParseFailure {
    std::size_t line{1};
    std::size_t column{1};
    std::string message;
    bool incomplete{false};
};

struct ParsedInput {
    InputKind kind{InputKind::Empty};
    std::unique_ptr<Expr> expression;
    StatementList statements;
    ParseFailure failure;
};

bool is_terminal(std::FILE* file) noexcept {
#ifdef _WIN32
    return file != nullptr && _isatty(_fileno(file)) != 0;
#else
    return file != nullptr && isatty(fileno(file)) != 0;
#endif
}

ReadResult read_line(std::FILE* input, std::string& line) {
    line.clear();
    if (input == nullptr) {
        return ReadResult::Error;
    }
    for (;;) {
        const int character = std::fgetc(input);
        if (character == EOF) {
            if (std::ferror(input) != 0) {
                return ReadResult::Error;
            }
            return line.empty() ? ReadResult::End : ReadResult::Line;
        }
        if (character == '\n') {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            return ReadResult::Line;
        }
        line.push_back(static_cast<char>(character));
    }
}

ParseFailure failure_from(const ParseError& error) {
    return {error.line(), error.column(), error.message(), error.incomplete()};
}

bool starts_with_statement_keyword(std::string_view source) {
    try {
        TokenStream tokens(source);
        if (tokens.done() || tokens.get().type != TokenType::Key) {
            return false;
        }
        const std::string keyword = tokens.get().text;
        if (keyword == "fun") {
            tokens.next();
            return !tokens.done() && tokens.get().type == TokenType::Id;
        }
        return keyword == "var" || keyword == "class" || keyword == "if" || keyword == "while" || keyword == "for" ||
               keyword == "return" || keyword == "yield" || keyword == "break" || keyword == "continue";
    } catch (const ParseError&) {
        return false;
    }
}

ParsedInput parse_input(std::string_view source) {
    ParseFailure expression_failure;
    std::string_view expression_source = source;
    while (!expression_source.empty() && (expression_source.back() == '\n' || expression_source.back() == '\r')) {
        expression_source.remove_suffix(1);
    }
    try {
        ParsedInput result;
        result.kind = InputKind::Expression;
        result.expression = Parser(expression_source).parse_exp();
        return result;
    } catch (const ParseError& error) {
        expression_failure = failure_from(error);
    }

    ParseFailure statement_failure;
    try {
        ParsedInput result;
        result.statements = Parser(source).parse_program();
        result.kind = result.statements.empty() ? InputKind::Empty : InputKind::Statements;
        return result;
    } catch (const ParseError& error) {
        statement_failure = failure_from(error);
    }

    ParsedInput result;
    if (expression_failure.incomplete || statement_failure.incomplete) {
        result.kind = InputKind::Incomplete;
        result.failure = statement_failure.incomplete ? std::move(statement_failure) : std::move(expression_failure);
        return result;
    }
    result.kind = InputKind::Error;
    result.failure =
        starts_with_statement_keyword(source) ? std::move(statement_failure) : std::move(expression_failure);
    return result;
}

void print_parse_error(std::string_view source_name, const ParseFailure& failure) {
    std::fprintf(stderr, "alang: parse error: %.*s:line %zu, column %zu: %s\n", static_cast<int>(source_name.size()),
        source_name.data(), failure.line, failure.column, failure.message.c_str());
}

bool execute_input(VM& vm, PlainObject& environment, ReplState& state, ParsedInput& input,
    std::string_view source_name) {
    Stack& stack = vm.current_thread()->stack;
    const int stack_base = stack.size();
    Compiler compiler(vm);
    int chunk = -1;
    try {
        chunk = input.kind == InputKind::Expression ? compiler.compile_repl(*input.expression, state, source_name)
                                                    : compiler.compile_repl(input.statements, state, source_name);
    } catch (const CompileError& error) {
        std::fprintf(stderr, "alang: compile error: %s\n", error.what());
        stack.truncate(stack_base);
        return false;
    }

    // Compilation commits names before execution. Initialize every new slot so
    // a runtime error before its declaration still leaves a deterministic null
    // value for later REPL inputs.
    for (const std::string& name : compiler.repl_declarations()) {
        const StringValue key = vm.make_string_value(name);
        if (environment.find_field(key) == nullptr) {
            environment.set_field(key, Value::null());
        }
    }

    stack.push(Value::from_plain_object(&environment));
    if (!vm.call(chunk, 1)) {
        const std::string trace = vm.current_thread()->error.get()->trace_text();
        std::fprintf(stderr, "alang: runtime error: %s\n", trace.c_str());
        stack.truncate(stack_base);
        vm.current_thread()->clear_error();
        return false;
    }

    if (input.kind == InputKind::Expression && stack.size() > stack_base) {
        const std::string text = print_text(stack.at(stack_base));
        std::fprintf(stdout, "%s\n", text.c_str());
    }
    stack.truncate(stack_base);
    return true;
}

} // namespace

int run_repl(std::size_t call_depth_limit) {
    VM vm;
    vm.set_call_depth_limit(call_depth_limit);
    register_standard_library(vm);
    PlainObject* environment = vm.allocate<PlainObject>();
    vm.current_thread()->stack.push(Value::from_plain_object(environment));
    const int persistent_stack_top = vm.current_thread()->stack.size();
    ReplState state;

    const bool interactive = is_terminal(stdin) && is_terminal(stdout);
    if (interactive) {
        const std::string banner = version_string();
        std::fprintf(stdout, "%s\n", banner.c_str());
    }

    std::string source;
    std::string line;
    std::size_t source_index = 1;
    for (;;) {
        if (interactive) {
            std::fputs(source.empty() ? ">>> " : "... ", stdout);
            std::fflush(stdout);
        }

        const ReadResult read = read_line(stdin, line);
        if (read == ReadResult::Error) {
            std::fputs("alang: failed to read REPL input\n", stderr);
            return 1;
        }
        if (read == ReadResult::End) {
            if (!source.empty()) {
                const std::string source_name = "<repl:" + std::to_string(source_index) + ">";
                const ParsedInput pending = parse_input(source);
                if (pending.kind == InputKind::Incomplete) {
                    print_parse_error(source_name, pending.failure);
                    return 1;
                }
            }
            if (interactive) {
                std::fputc('\n', stdout);
            }
            return 0;
        }

        source += line;
        source.push_back('\n');
        ParsedInput input = parse_input(source);
        if (input.kind == InputKind::Incomplete) {
            continue;
        }

        const std::string source_name = "<repl:" + std::to_string(source_index++) + ">";
        if (input.kind == InputKind::Error) {
            print_parse_error(source_name, input.failure);
        } else if (input.kind != InputKind::Empty) {
            execute_input(vm, *environment, state, input, source_name);
        }
        vm.current_thread()->stack.truncate(persistent_stack_top);
        source.clear();
    }
}

} // namespace alang::cli
