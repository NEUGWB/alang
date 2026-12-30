#include "alang/parser.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

using namespace alang;

static const LiteralExpr& literal(const Expr& expr) {
    assert(expr.type == ExprType::Literal);
    return static_cast<const LiteralExpr&>(expr);
}

static const IdentifierExpr& identifier(const Expr& expr, const char* name) {
    assert(expr.type == ExprType::Identifier);
    const auto& result = static_cast<const IdentifierExpr&>(expr);
    assert(result.name == name);
    return result;
}

static const UnaryExpr& unary(const Expr& expr, const char* op) {
    assert(expr.type == ExprType::Unary);
    const auto& result = static_cast<const UnaryExpr&>(expr);
    assert(result.op == op);
    return result;
}

static const BinaryExpr& binary(const Expr& expr, const char* op) {
    assert(expr.type == ExprType::Binary);
    const auto& result = static_cast<const BinaryExpr&>(expr);
    assert(result.op == op);
    return result;
}

static const ConditionalExpr& conditional(const Expr& expr) {
    assert(expr.type == ExprType::Conditional);
    return static_cast<const ConditionalExpr&>(expr);
}

static const MemberExpr& member(const Expr& expr, const char* name) {
    assert(expr.type == ExprType::Member);
    const auto& result = static_cast<const MemberExpr&>(expr);
    assert(result.name == name);
    return result;
}

static const IndexExpr& index(const Expr& expr) {
    assert(expr.type == ExprType::Index);
    return static_cast<const IndexExpr&>(expr);
}

static const CallExpr& call(const Expr& expr, std::size_t argument_count) {
    assert(expr.type == ExprType::Call);
    const auto& result = static_cast<const CallExpr&>(expr);
    assert(result.arguments.size() == argument_count);
    return result;
}

static const ObjectExpr& object(const Expr& expr, std::size_t field_count) {
    assert(expr.type == ExprType::Object);
    const auto& result = static_cast<const ObjectExpr&>(expr);
    assert(result.fields.size() == field_count);
    return result;
}

static void test_precedence() {
    const std::unique_ptr<Expr> expr = Parser("1 + 2 * 3 - 4 / 2").parse_exp();

    const BinaryExpr& subtract = binary(*expr, "-");
    const BinaryExpr& add = binary(*subtract.left, "+");
    const BinaryExpr& multiply = binary(*add.right, "*");
    const BinaryExpr& divide = binary(*subtract.right, "/");

    assert(std::get<std::int64_t>(literal(*add.left).value) == 1);
    assert(std::get<std::int64_t>(literal(*multiply.left).value) == 2);
    assert(std::get<std::int64_t>(literal(*multiply.right).value) == 3);
    assert(std::get<std::int64_t>(literal(*divide.left).value) == 4);
    assert(std::get<std::int64_t>(literal(*divide.right).value) == 2);
}

static void test_conditional_precedence() {
    const auto first = Parser("a or b ? c : d").parse_exp();
    const auto& outer = conditional(*first);
    binary(*outer.condition, "or");
    identifier(*outer.true_branch, "c");
    identifier(*outer.false_branch, "d");

    const auto right = Parser("a ? b : c ? d : e").parse_exp();
    identifier(*conditional(*right).condition, "a");
    identifier(*conditional(*conditional(*right).false_branch).condition, "c");

    const auto middle = Parser("a ? b ? c : d : e").parse_exp();
    identifier(*conditional(*conditional(*middle).true_branch).condition, "b");

    const auto grouped = Parser("(a ? b : c) + d").parse_exp();
    assert(binary(*grouped, "+").left->parenthesized);

    bool missing_colon = false;
    try {
        (void)Parser("a ? b").parse_exp();
    } catch (const ParseError&) {
        missing_colon = true;
    }
    assert(missing_colon);
}

static void test_null_coalescing_precedence() {
    const auto chained = Parser("a ?? b ?? c").parse_exp();
    identifier(*binary(*chained, "??").left, "a");
    identifier(*binary(*binary(*chained, "??").right, "??").left, "b");

    const auto logical = Parser("a or b ?? c and d").parse_exp();
    const auto& coalesce = binary(*logical, "??");
    binary(*coalesce.left, "or");
    binary(*coalesce.right, "and");

    const auto ternary = Parser("a ?? b ? c : d").parse_exp();
    binary(*conditional(*ternary).condition, "??");
    const auto branch = Parser("a ? b ?? c : d").parse_exp();
    binary(*conditional(*branch).true_branch, "??");
}

static void test_parentheses_unary_and_number_conversion() {
    const std::unique_ptr<Expr> expr = Parser("( 1_000 + 2 ) * -3.5").parse_exp();
    const BinaryExpr& multiply = binary(*expr, "*");
    const BinaryExpr& add = binary(*multiply.left, "+");
    const UnaryExpr& negative = unary(*multiply.right, "-");

    assert(std::get<std::int64_t>(literal(*add.left).value) == 1000);
    assert(std::get<std::int64_t>(literal(*add.right).value) == 2);
    assert(std::fabs(std::get<double>(literal(*negative.operand).value) - 3.5) < 1e-12);
}

static void test_literals() {
    const auto string_expr = Parser("'it\\'s'").parse_exp();
    assert(std::get<std::string>(literal(*string_expr).value) == "it's");

    const auto multiline_expr = Parser("'''first\nsecond'''").parse_exp();
    assert(std::get<std::string>(literal(*multiline_expr).value) == "first\nsecond");
    assert(multiline_expr->line == 1 && multiline_expr->column == 1);

    const auto null_expr = Parser("null").parse_exp();
    assert(std::holds_alternative<std::nullptr_t>(literal(*null_expr).value));

    const auto true_expr = Parser("true").parse_exp();
    assert(std::get<bool>(literal(*true_expr).value));

    const auto false_expr = Parser("false").parse_exp();
    assert(!std::get<bool>(literal(*false_expr).value));
}

static void test_decoded_literals() {
    const auto expr = Parser("-0x2a + 0o52 * 0B10 + 1_2.5e-1").parse_exp();
    const auto& sum = binary(*expr, "+");
    const auto& first = binary(*sum.left, "+");
    const auto& negative = unary(*first.left, "-");
    const auto& product = binary(*first.right, "*");
    assert(std::get<std::int64_t>(literal(*negative.operand).value) == 42);
    assert(std::get<std::int64_t>(literal(*product.left).value) == 42);
    assert(std::get<std::int64_t>(literal(*product.right).value) == 2);
    assert(std::get<double>(literal(*sum.right).value) == 1.25);

    const auto escaped = Parser(R"('a\n\0\x42\\')").parse_exp();
    assert(std::get<std::string>(literal(*escaped).value) == std::string("a\n\0B\\", 5));
    assert(escaped->line == 1 && escaped->column == 1);

    const auto value = Parser(R"({'\x61': 0x2A, 0b10: 1e0})").parse_exp();
    const auto& fields = object(*value, 2).fields;
    assert(std::get<std::string>(literal(*fields[0].key).value) == "a");
    assert(std::get<std::int64_t>(literal(*fields[0].value).value) == 42);
    assert(std::get<std::int64_t>(literal(*fields[1].key).value) == 2);
    assert(std::get<double>(literal(*fields[1].value).value) == 1.0);
}

static void test_identifier_expression() {
    const auto expr = Parser("value + 1").parse_exp();
    const BinaryExpr& add = binary(*expr, "+");
    (void)identifier(*add.left, "value");
    assert(std::get<std::int64_t>(literal(*add.right).value) == 1);
}

static void test_object_expression() {
    const auto expression = Parser("{.name: 'alang', 'count': 2, key + 1: make(),}").parse_exp();
    const ObjectExpr& value = object(*expression, 3);

    assert(std::get<std::string>(literal(*value.fields[0].key).value) == "name");
    assert(std::get<std::string>(literal(*value.fields[0].value).value) == "alang");
    assert(std::get<std::string>(literal(*value.fields[1].key).value) == "count");
    assert(std::get<std::int64_t>(literal(*value.fields[1].value).value) == 2);
    (void)binary(*value.fields[2].key, "+");
    (void)call(*value.fields[2].value, 0);

    const auto empty = Parser("{}").parse_exp();
    (void)object(*empty, 0);

    bool assignment_separator_rejected = false;
    try {
        (void)Parser("{.name = 'alang'}").parse_exp();
    } catch (const ParseError& error) {
        assignment_separator_rejected = std::string(error.what()).find("expected ':'") != std::string::npos;
    }
    assert(assignment_separator_rejected);
}

static void test_array_expression() {
    const auto expression = Parser("[1, 2 + 3, [4],]").parse_exp();
    assert(expression->type == ExprType::Array);
    const auto& array = static_cast<const ArrayExpr&>(*expression);
    assert(array.elements.size() == 3);
    assert(std::get<std::int64_t>(literal(*array.elements[0]).value) == 1);
    (void)binary(*array.elements[1], "+");
    assert(array.elements[2]->type == ExprType::Array);
    assert(static_cast<const ArrayExpr&>(*array.elements[2]).elements.size() == 1);

    const auto empty = Parser("[]").parse_exp();
    assert(empty->type == ExprType::Array);
    assert(static_cast<const ArrayExpr&>(*empty).elements.empty());

    const auto indexed = Parser("[10,\n 20][1]").parse_exp();
    const IndexExpr& access = index(*indexed);
    assert(access.object->type == ExprType::Array);
    assert(static_cast<const ArrayExpr&>(*access.object).elements.size() == 2);
    assert(std::get<std::int64_t>(literal(*access.key).value) == 1);

    for (const char* source : {"[1 2]", "[1,,2]"}) {
        bool rejected = false;
        try {
            (void)Parser(source).parse_exp();
        } catch (const ParseError&) {
            rejected = true;
        }
        assert(rejected);
    }
}

static void test_variable_declaration() {
    const std::unique_ptr<Statement> statement = Parser("var total = 1 + 2 * 3").parse_statement();
    assert(statement->type == StatementType::VarDecl);

    const auto& declaration = static_cast<const VarDeclStatement&>(*statement);
    assert(declaration.names.size() == 1);
    assert(declaration.names[0] == "total");
    assert(declaration.values.size() == 1);
    const BinaryExpr& add = binary(*declaration.values[0], "+");
    const BinaryExpr& multiply = binary(*add.right, "*");
    assert(std::get<std::int64_t>(literal(*add.left).value) == 1);
    assert(std::get<std::int64_t>(literal(*multiply.left).value) == 2);
    assert(std::get<std::int64_t>(literal(*multiply.right).value) == 3);

    const std::unique_ptr<Statement> multiple = Parser("var left, right = 1, pair()").parse_statement();
    const auto& declarations = static_cast<const VarDeclStatement&>(*multiple);
    assert(declarations.names.size() == 2);
    assert(declarations.names[0] == "left");
    assert(declarations.names[1] == "right");
    assert(declarations.values.size() == 2);
    assert(std::get<std::int64_t>(literal(*declarations.values[0]).value) == 1);
    (void)call(*declarations.values[1], 0);
}

static void test_assignment() {
    const std::unique_ptr<Statement> statement = Parser("total = total + 1").parse_statement();
    assert(statement->type == StatementType::Assign);

    const auto& assignment = static_cast<const AssignStatement&>(*statement);
    assert(assignment.names.size() == 1);
    assert(assignment.names[0] == "total");
    assert(assignment.values.size() == 1);
    const BinaryExpr& add = binary(*assignment.values[0], "+");
    (void)identifier(*add.left, "total");
    assert(std::get<std::int64_t>(literal(*add.right).value) == 1);

    const std::unique_ptr<Statement> multiple = Parser("left, right = right, left").parse_statement();
    assert(multiple->type == StatementType::Assign);
    const auto& swap = static_cast<const AssignStatement&>(*multiple);
    assert(swap.names.size() == 2);
    assert(swap.names[0] == "left");
    assert(swap.names[1] == "right");
    assert(swap.values.size() == 2);
    (void)identifier(*swap.values[0], "right");
    (void)identifier(*swap.values[1], "left");
}

static void test_compound_assignment() {
    constexpr std::pair<std::string_view, std::string_view> operators[] = {
        {"+=", "+"}, {"-=", "-"}, {"*=", "*"}, {"/=", "/"}, {"//=", "//"}, {"%=", "%"},
        {"&=", "&"}, {"|=", "|"}, {"~=", "~"}, {"<<=", "<<"}, {">>=", ">>"}, {"??=", "??"},
    };
    for (const auto& [token, binary_op] : operators) {
        const std::unique_ptr<Statement> statement = Parser("value " + std::string(token) + " 2").parse_statement();
        assert(statement->type == StatementType::CompoundAssign);
        const auto& assignment = static_cast<const CompoundAssignStatement&>(*statement);
        (void)identifier(*assignment.target, "value");
        assert(assignment.op == binary_op);
        assert(std::get<std::int64_t>(literal(*assignment.value).value) == 2);
    }

    const auto member = Parser("object.field += 3").parse_statement();
    assert(member->type == StatementType::CompoundAssign);
    const auto& member_assignment = static_cast<const CompoundAssignStatement&>(*member);
    assert(member_assignment.target->type == ExprType::Member);
    assert(static_cast<const MemberExpr&>(*member_assignment.target).name == "field");

    const auto index = Parser("object[key()] <<= 1").parse_statement();
    assert(index->type == StatementType::CompoundAssign);
    const auto& index_assignment = static_cast<const CompoundAssignStatement&>(*index);
    assert(index_assignment.target->type == ExprType::Index);
    const auto& indexed = static_cast<const IndexExpr&>(*index_assignment.target);
    (void)call(*indexed.key, 0);

    const auto null_member = Parser("object.field ??= 3").parse_statement();
    assert(null_member->type == StatementType::CompoundAssign);
    const auto& null_member_assignment = static_cast<const CompoundAssignStatement&>(*null_member);
    assert(null_member_assignment.op == "??" && null_member_assignment.target->type == ExprType::Member);

    const auto null_index = Parser("object[key()] ??= 3").parse_statement();
    assert(null_index->type == StatementType::CompoundAssign);
    const auto& null_index_assignment = static_cast<const CompoundAssignStatement&>(*null_index);
    assert(null_index_assignment.op == "??" && null_index_assignment.target->type == ExprType::Index);

    for (std::string_view source : {"left, right += 1", "(left + right) += 1", "value **= 2"}) {
        bool rejected = false;
        try {
            (void)Parser(source).parse_statement();
        } catch (const ParseError&) {
            rejected = true;
        }
        assert(rejected);
    }
}

static void test_call_statement_and_program() {
    const std::unique_ptr<Statement> statement = Parser("print(total + 1)").parse_statement();
    assert(statement->type == StatementType::Expression);
    const auto& expression = static_cast<const ExpressionStatement&>(*statement);
    const CallExpr& output = call(*expression.expression, 1);
    (void)identifier(*output.callee, "print");
    const BinaryExpr& add = binary(*output.arguments[0], "+");
    (void)identifier(*add.left, "total");

    StatementList program = Parser("\nvar total = 1 + 2\n"
                                   "\n"
                                   "total = total * 3;\n"
                                   "print(total)\n")
                                .parse_program();
    assert(program.size() == 3);
    assert(program[0]->type == StatementType::VarDecl);
    assert(program[1]->type == StatementType::Assign);
    assert(program[2]->type == StatementType::Expression);
}

static void test_block_statement() {
    const std::unique_ptr<Statement> statement = Parser(R"(
{
    var outer = 1
    {
        var inner = outer
    }
}
)")
                                                     .parse_statement();

    assert(statement->type == StatementType::Block);
    const auto& block = static_cast<const BlockStatement&>(*statement);
    assert(block.body.size() == 2);
    assert(block.body[0]->type == StatementType::VarDecl);
    assert(block.body[1]->type == StatementType::Block);
    const auto& nested = static_cast<const BlockStatement&>(*block.body[1]);
    assert(nested.body.size() == 1);
    assert(nested.body[0]->type == StatementType::VarDecl);
}

static void test_if_statement() {
    const std::unique_ptr<Statement> statement = Parser(R"(
if ( false ) {
    print(1)
}
elseif ( value > 1 ) {
    value = 2
    print(value)
}
elseif ( true ) {
}
else {
    print(3)
}
)")
                                                     .parse_statement();

    assert(statement->type == StatementType::If);
    const auto& if_statement = static_cast<const IfStatement&>(*statement);
    assert(if_statement.branches.size() == 3);
    assert(!std::get<bool>(literal(*if_statement.branches[0].condition).value));
    assert(if_statement.branches[0].body.size() == 1);
    (void)binary(*if_statement.branches[1].condition, ">");
    assert(if_statement.branches[1].body.size() == 2);
    assert(std::get<bool>(literal(*if_statement.branches[2].condition).value));
    assert(if_statement.branches[2].body.empty());
    assert(if_statement.else_body.has_value());
    assert(if_statement.else_body->size() == 1);

    const auto nested = Parser(R"(
if ( true ) {
    if ( false ) {
        print(1)
    }
    else {
        print(2)
    }
}
)")
                            .parse_statement();
    const auto& outer = static_cast<const IfStatement&>(*nested);
    assert(outer.branches[0].body.size() == 1);
    assert(outer.branches[0].body[0]->type == StatementType::If);
}

static void test_while_statement() {
    const std::unique_ptr<Statement> statement = Parser(R"(
while ( value < 10 ) {
    value = value + 1
    if ( value == 5 ) {
        continue
    }
    break
}
)")
                                                     .parse_statement();

    assert(statement->type == StatementType::While);
    const auto& loop = static_cast<const WhileStatement&>(*statement);
    (void)binary(*loop.condition, "<");
    assert(loop.body.size() == 3);
    assert(loop.body[0]->type == StatementType::Assign);
    assert(loop.body[1]->type == StatementType::If);
    assert(loop.body[2]->type == StatementType::Break);

    const auto& conditional = static_cast<const IfStatement&>(*loop.body[1]);
    assert(conditional.branches[0].body.size() == 1);
    assert(conditional.branches[0].body[0]->type == StatementType::Continue);

    const std::unique_ptr<Statement> nested = Parser(R"(
while ( true ) {
    while ( false ) {
        break
    }
    continue
}
)")
                                                  .parse_statement();
    const auto& outer = static_cast<const WhileStatement&>(*nested);
    assert(outer.body.size() == 2);
    assert(outer.body[0]->type == StatementType::While);
    assert(outer.body[1]->type == StatementType::Continue);
}

static void test_for_statement() {
    const std::unique_ptr<Statement> statement = Parser(R"(
for (first, second, third in make_iterator()) {
    if (first == second) {
        continue
    }
    print(third)
}
)")
                                                     .parse_statement();

    assert(statement->type == StatementType::For);
    const auto& loop = static_cast<const ForStatement&>(*statement);
    assert((loop.names == std::vector<std::string>{"first", "second", "third"}));
    assert(loop.iterator->type == ExprType::Call);
    assert(loop.body.size() == 2);
    assert(loop.body[0]->type == StatementType::If);
    assert(loop.body[1]->type == StatementType::Expression);

    const auto& conditional = static_cast<const IfStatement&>(*loop.body[0]);
    assert(conditional.branches[0].body.size() == 1);
    assert(conditional.branches[0].body[0]->type == StatementType::Continue);
}

static void test_function_definition_and_call() {
    const std::unique_ptr<Statement> definition = Parser(R"(
fun add(left, right) {
    var result = left + right
    return result
}
)")
                                                      .parse_statement();

    assert(definition->type == StatementType::VarDecl);
    const auto& declaration = static_cast<const VarDeclStatement&>(*definition);
    assert(declaration.names.size() == 1);
    assert(declaration.names[0] == "add");
    assert(declaration.values.size() == 1);
    assert(declaration.values[0]->type == ExprType::Function);
    const auto& function = static_cast<const FunctionExpr&>(*declaration.values[0]);
    assert(function.parameters.size() == 2);
    assert(function.parameters[0] == "left");
    assert(function.parameters[1] == "right");
    assert(function.body.size() == 2);
    assert(function.body[0]->type == StatementType::VarDecl);
    assert(function.body[1]->type == StatementType::Return);
    const auto& return_statement = static_cast<const ReturnStatement&>(*function.body[1]);
    assert(return_statement.values.size() == 1);
    (void)identifier(*return_statement.values[0], "result");

    const std::unique_ptr<Statement> print = Parser("print(add(1, 2 * 3))").parse_statement();
    const auto& output_statement = static_cast<const ExpressionStatement&>(*print);
    const CallExpr& output = call(*output_statement.expression, 1);
    (void)identifier(*output.callee, "print");
    const CallExpr& invocation = call(*output.arguments[0], 2);
    (void)identifier(*invocation.callee, "add");
    (void)binary(*invocation.arguments[1], "*");

    const std::unique_ptr<Statement> invocation_statement = Parser("add(41, 1)").parse_statement();
    assert(invocation_statement->type == StatementType::Expression);
    (void)call(*static_cast<const ExpressionStatement&>(*invocation_statement).expression, 2);

    const std::unique_ptr<Statement> empty = Parser("fun noop( ) { return }").parse_statement();
    const auto& noop_declaration = static_cast<const VarDeclStatement&>(*empty);
    const auto& noop = static_cast<const FunctionExpr&>(*noop_declaration.values[0]);
    assert(noop.parameters.empty());
    const auto& empty_return = static_cast<const ReturnStatement&>(*noop.body[0]);
    assert(empty_return.values.empty());

    const std::unique_ptr<Statement> multiple_return =
        Parser("fun pair(left, right) { return left, right }").parse_statement();
    const auto& pair_declaration = static_cast<const VarDeclStatement&>(*multiple_return);
    const auto& pair = static_cast<const FunctionExpr&>(*pair_declaration.values[0]);
    const auto& pair_return = static_cast<const ReturnStatement&>(*pair.body[0]);
    assert(pair_return.values.size() == 2);
    (void)identifier(*pair_return.values[0], "left");
    (void)identifier(*pair_return.values[1], "right");

    const std::unique_ptr<Statement> anonymous_declaration = Parser(R"(
var add = fun(left, right) {
    var result = left + right
    return result
}
)")
                                                                 .parse_statement();
    assert(anonymous_declaration->type == StatementType::VarDecl);
    const auto& anonymous_var = static_cast<const VarDeclStatement&>(*anonymous_declaration);
    assert(anonymous_var.names == declaration.names);
    assert(anonymous_var.values[0]->type == declaration.values[0]->type);
    const auto& anonymous = static_cast<const FunctionExpr&>(*anonymous_var.values[0]);
    assert(anonymous.parameters == function.parameters);
    assert(anonymous.body.size() == function.body.size());

    const auto immediate = Parser("fun(value) { return value }(42)").parse_exp();
    const CallExpr& anonymous_call = call(*immediate, 1);
    assert(anonymous_call.callee->type == ExprType::Function);
    const auto& callee = static_cast<const FunctionExpr&>(*anonymous_call.callee);
    assert(callee.parameters.size() == 1);
    assert(callee.parameters[0] == "value");
}

static void test_arrow_functions() {
    const auto expression = Parser("fun(x) => x * 2").parse_exp();
    const auto& function = static_cast<const FunctionExpr&>(*expression);
    assert(function.parameters.size() == 1 && function.parameters[0] == "x");
    assert(!function.variadic && function.body.size() == 1);
    const auto& result = static_cast<const ReturnStatement&>(*function.body[0]);
    assert(result.values.size() == 1);
    const auto& product = binary(*result.values[0], "*");
    identifier(*product.left, "x");
    assert(std::get<std::int64_t>(literal(*product.right).value) == 2);

    const auto definition = Parser("fun double(x) => x * 2").parse_statement();
    const auto& declaration = static_cast<const VarDeclStatement&>(*definition);
    assert(declaration.names.size() == 1 && declaration.names[0] == "double");
    assert(declaration.values[0]->type == ExprType::Function);

    const auto nested = Parser("fun(x) => fun(y) => x + y").parse_exp();
    const auto& outer_return = static_cast<const ReturnStatement&>(
        *static_cast<const FunctionExpr&>(*nested).body[0]);
    assert(outer_return.values[0]->type == ExprType::Function);

    const auto immediate = Parser("(fun(x) => x * 2)(21)").parse_exp();
    assert(call(*immediate, 1).callee->type == ExprType::Function);

    for (std::string_view source : {"x => x * 2", "(x) => x * 2"}) {
        const auto shorthand = Parser(source).parse_exp();
        const auto& shorthand_function = static_cast<const FunctionExpr&>(*shorthand);
        assert(shorthand_function.parameters.size() == 1 && shorthand_function.parameters[0] == "x");
        assert(!shorthand_function.variadic && shorthand_function.body.size() == 1);
        const auto& shorthand_return = static_cast<const ReturnStatement&>(*shorthand_function.body[0]);
        assert(shorthand_return.values.size() == 1);
        assert(shorthand_return.values[0]->type == ExprType::Binary);
    }

    const auto zero = Parser("() => 42").parse_exp();
    const auto& zero_function = static_cast<const FunctionExpr&>(*zero);
    assert(zero_function.parameters.empty() && !zero_function.variadic);

    const auto pair = Parser("(left, right) => left + right").parse_exp();
    const auto& pair_function = static_cast<const FunctionExpr&>(*pair);
    assert((pair_function.parameters == std::vector<std::string>{"left", "right"}));

    const auto variadic = Parser("(...) => ...").parse_exp();
    const auto& variadic_function = static_cast<const FunctionExpr&>(*variadic);
    assert(variadic_function.parameters.empty() && variadic_function.variadic);

    const auto prefixed_variadic = Parser("(first, second, ...) => first").parse_exp();
    const auto& prefixed_function = static_cast<const FunctionExpr&>(*prefixed_variadic);
    assert((prefixed_function.parameters == std::vector<std::string>{"first", "second"}));
    assert(prefixed_function.variadic);

    const auto nested_shorthand = Parser("x => y => x + y").parse_exp();
    const auto& nested_return = static_cast<const ReturnStatement&>(
        *static_cast<const FunctionExpr&>(*nested_shorthand).body[0]);
    assert(nested_return.values[0]->type == ExprType::Function);

    const auto immediate_shorthand = Parser("(x => x * 2)(21)").parse_exp();
    assert(call(*immediate_shorthand, 1).callee->type == ExprType::Function);

    const auto grouped = Parser("(x) + 1").parse_exp();
    const auto& grouped_binary = binary(*grouped, "+");
    assert(grouped_binary.left->parenthesized);
    identifier(*grouped_binary.left, "x");

    bool missing_body = false;
    try {
        (void)Parser("fun(x) =>").parse_exp();
    } catch (const ParseError&) {
        missing_body = true;
    }
    assert(missing_body);

    for (std::string_view source : {"x =>", "() =>", "(x, y) =>"}) {
        bool rejected = false;
        try {
            (void)Parser(source).parse_exp();
        } catch (const ParseError&) {
            rejected = true;
        }
        assert(rejected);
    }
}

static void test_variadic_functions() {
    const std::unique_ptr<Statement> definition = Parser(R"(
fun collect(...) {
    var first, second = ...
    return first, second, ...
}
)")
                                                      .parse_statement();
    const auto& declaration = static_cast<const VarDeclStatement&>(*definition);
    const auto& function = static_cast<const FunctionExpr&>(*declaration.values[0]);
    assert(function.variadic);
    assert(function.parameters.empty());
    const auto& capture = static_cast<const VarDeclStatement&>(*function.body[0]);
    assert(capture.values.size() == 1);
    assert(capture.values[0]->type == ExprType::Varargs);
    const auto& result = static_cast<const ReturnStatement&>(*function.body[1]);
    assert(result.values.size() == 3);
    assert(result.values[2]->type == ExprType::Varargs);

    const std::unique_ptr<Expr> anonymous_expression = Parser("fun(...) { return ... }").parse_exp();
    const auto& anonymous = static_cast<const FunctionExpr&>(*anonymous_expression);
    assert(anonymous.variadic);
    assert(anonymous.parameters.empty());

    const std::unique_ptr<Statement> prefixed_definition =
        Parser("fun relay(first, second, ...) { return first, second, ... }").parse_statement();
    const auto& prefixed_declaration = static_cast<const VarDeclStatement&>(*prefixed_definition);
    const auto& prefixed = static_cast<const FunctionExpr&>(*prefixed_declaration.values[0]);
    assert((prefixed.parameters == std::vector<std::string>{"first", "second"}));
    assert(prefixed.variadic);

    const std::unique_ptr<Statement> class_definition =
        Parser("class Collector { fun collect(...) { return ... } }").parse_statement();
    const auto& collector = static_cast<const ClassDefinitionStatement&>(*class_definition);
    assert(collector.methods.size() == 1);
    assert(collector.methods[0].variadic);
    assert(collector.methods[0].parameters.empty());

    const std::unique_ptr<Statement> prefixed_class =
        Parser("class Relay { fun send(self, first, ...) { return first, ... } }").parse_statement();
    const auto& relay = static_cast<const ClassDefinitionStatement&>(*prefixed_class);
    assert((relay.methods[0].parameters == std::vector<std::string>{"self", "first"}));
    assert(relay.methods[0].variadic);

    const std::unique_ptr<Expr> forwarding = Parser("collect(0, ...)").parse_exp();
    const CallExpr& invocation = call(*forwarding, 2);
    assert(invocation.arguments[1]->type == ExprType::Varargs);

    for (std::string_view source : {"fun invalid(..., value) { return value }",
             "fun invalid(value, ..., extra) { return value }", "fun invalid(value,) { return value }"}) {
        bool rejected = false;
        try {
            (void)Parser(source).parse_statement();
        } catch (const ParseError&) {
            rejected = true;
        }
        assert(rejected);
    }
}

static void test_yield_statement() {
    const std::unique_ptr<Statement> empty = Parser("yield").parse_statement();
    assert(empty->type == StatementType::Yield);
    assert(static_cast<const YieldStatement&>(*empty).values.empty());

    const std::unique_ptr<Statement> multiple = Parser("yield 1, value").parse_statement();
    assert(multiple->type == StatementType::Yield);
    const auto& values = static_cast<const YieldStatement&>(*multiple).values;
    assert(values.size() == 2);
    assert(std::get<std::int64_t>(literal(*values[0]).value) == 1);
    (void)identifier(*values[1], "value");

    const std::unique_ptr<Statement> variadic = Parser("yield ...").parse_statement();
    const auto& variadic_values = static_cast<const YieldStatement&>(*variadic).values;
    assert(variadic_values.size() == 1);
    assert(variadic_values[0]->type == ExprType::Varargs);
}

static void test_member_access_and_call() {
    const auto field = Parser("'hello'.size").parse_exp();
    const MemberExpr& size = member(*field, "size");
    assert(std::get<std::string>(literal(*size.object).value) == "hello");

    const auto method = Parser("text.sub(0, 1)").parse_exp();
    const CallExpr& invocation = call(*method, 2);
    const MemberExpr& sub = member(*invocation.callee, "sub");
    (void)identifier(*sub.object, "text");
    assert(std::get<std::int64_t>(literal(*invocation.arguments[0]).value) == 0);
    assert(std::get<std::int64_t>(literal(*invocation.arguments[1]).value) == 1);

    const auto chain = Parser("make().value.size").parse_exp();
    const MemberExpr& chain_size = member(*chain, "size");
    const MemberExpr& value = member(*chain_size.object, "value");
    (void)call(*value.object, 0);

    const auto statement = Parser("text.sub(2)").parse_statement();
    assert(statement->type == StatementType::Expression);
    (void)call(*static_cast<const ExpressionStatement&>(*statement).expression, 1);

    const auto indexed = Parser("values[40 + 2].name['suffix']").parse_exp();
    const IndexExpr& suffix = index(*indexed);
    assert(std::get<std::string>(literal(*suffix.key).value) == "suffix");
    const MemberExpr& indexed_name = member(*suffix.object, "name");
    const IndexExpr& answer = index(*indexed_name.object);
    (void)identifier(*answer.object, "values");
    (void)binary(*answer.key, "+");

    const auto indexed_call = Parser("callbacks[key](42)").parse_exp();
    const CallExpr& callback = call(*indexed_call, 1);
    const IndexExpr& callback_index = index(*callback.callee);
    (void)identifier(*callback_index.object, "callbacks");
    (void)identifier(*callback_index.key, "key");
}

static void test_class_new_and_member_assignment() {
    const auto definition = Parser(R"(
class Counter {
    fun add(self, step) {
        self.value = self.value + step
        return self.value
    }
}
)")
                                .parse_statement();
    assert(definition->type == StatementType::ClassDefinition);
    const auto& counter = static_cast<const ClassDefinitionStatement&>(*definition);
    assert(counter.name == "Counter");
    assert(!counter.base_name.has_value());
    assert(counter.methods.size() == 1);
    assert(counter.methods[0].name == "add");
    assert(counter.methods[0].parameters.size() == 2);
    assert(counter.methods[0].parameters[0] == "self");
    assert(counter.methods[0].parameters[1] == "step");
    assert(counter.methods[0].body.size() == 2);
    assert(counter.methods[0].body[0]->type == StatementType::MemberAssign);

    const auto& assignment = static_cast<const MemberAssignStatement&>(*counter.methods[0].body[0]);
    assert(assignment.name == "value");
    (void)identifier(*assignment.object, "self");
    (void)binary(*assignment.value, "+");

    const auto construction = Parser("new Alias").parse_exp();
    assert(construction->type == ExprType::New);
    assert(static_cast<const NewExpr&>(*construction).class_variable == "Alias");

    const auto field_assignment = Parser("object.value = 42").parse_statement();
    assert(field_assignment->type == StatementType::MemberAssign);
    const auto& member_assignment = static_cast<const MemberAssignStatement&>(*field_assignment);
    assert(member_assignment.name == "value");
    (void)identifier(*member_assignment.object, "object");
    assert(std::get<std::int64_t>(literal(*member_assignment.value).value) == 42);

    const auto index_assignment = Parser("object[40 + 2] = 'answer'").parse_statement();
    assert(index_assignment->type == StatementType::IndexAssign);
    const auto& indexed = static_cast<const IndexAssignStatement&>(*index_assignment);
    (void)identifier(*indexed.object, "object");
    (void)binary(*indexed.key, "+");
    assert(std::get<std::string>(literal(*indexed.value).value) == "answer");

    const auto inherited = Parser("class Child extends Counter {}").parse_statement();
    const auto& child = static_cast<const ClassDefinitionStatement&>(*inherited);
    assert(child.name == "Child");
    assert(child.base_name.has_value() && *child.base_name == "Counter");
    assert(child.methods.empty());
}

static void test_lua_operator_precedence() {
    const auto logical = Parser("true or false and true").parse_exp();
    const BinaryExpr& logical_or = binary(*logical, "or");
    const BinaryExpr& logical_and = binary(*logical_or.right, "and");
    assert(std::get<bool>(literal(*logical_or.left).value));
    assert(!std::get<bool>(literal(*logical_and.left).value));
    assert(std::get<bool>(literal(*logical_and.right).value));

    const auto precedence = Parser("1 == 2 | 3 ~ 4 & 5 << 6 + 7 * 8").parse_exp();
    const BinaryExpr& equal = binary(*precedence, "==");
    const BinaryExpr& bit_or = binary(*equal.right, "|");
    const BinaryExpr& bit_xor = binary(*bit_or.right, "~");
    const BinaryExpr& bit_and = binary(*bit_xor.right, "&");
    const BinaryExpr& shift = binary(*bit_and.right, "<<");
    const BinaryExpr& add = binary(*shift.right, "+");
    const BinaryExpr& multiply = binary(*add.right, "*");
    assert(std::get<std::int64_t>(literal(*equal.left).value) == 1);
    assert(std::get<std::int64_t>(literal(*bit_or.left).value) == 2);
    assert(std::get<std::int64_t>(literal(*bit_xor.left).value) == 3);
    assert(std::get<std::int64_t>(literal(*bit_and.left).value) == 4);
    assert(std::get<std::int64_t>(literal(*shift.left).value) == 5);
    assert(std::get<std::int64_t>(literal(*add.left).value) == 6);
    assert(std::get<std::int64_t>(literal(*multiply.left).value) == 7);
    assert(std::get<std::int64_t>(literal(*multiply.right).value) == 8);
}

static void test_associativity_and_unary() {
    bool removed_concat_rejected = false;
    try {
        (void)Parser("'left' .. 'right'").parse_exp();
    } catch (const ParseError&) {
        removed_concat_rejected = true;
    }
    assert(removed_concat_rejected);

    const auto floor_divide = Parser("16 // 4 // 2").parse_exp();
    const BinaryExpr& outer_divide = binary(*floor_divide, "//");
    const BinaryExpr& inner_divide = binary(*outer_divide.left, "//");
    assert(std::get<std::int64_t>(literal(*inner_divide.left).value) == 16);
    assert(std::get<std::int64_t>(literal(*inner_divide.right).value) == 4);
    assert(std::get<std::int64_t>(literal(*outer_divide.right).value) == 2);

    const auto bit_not = Parser("~ 1 & 2").parse_exp();
    const BinaryExpr& bit_and = binary(*bit_not, "&");
    const UnaryExpr& complement = unary(*bit_and.left, "~");
    assert(std::get<std::int64_t>(literal(*complement.operand).value) == 1);

    const auto unary_ops = Parser("! ~ - + false and true").parse_exp();
    const BinaryExpr& logical_and = binary(*unary_ops, "and");
    const UnaryExpr& logical_not = unary(*logical_and.left, "!");
    const UnaryExpr& complement_nested = unary(*logical_not.operand, "~");
    const UnaryExpr& negative = unary(*complement_nested.operand, "-");
    const UnaryExpr& positive = unary(*negative.operand, "+");
    assert(!std::get<bool>(literal(*positive.operand).value));
    assert(std::get<bool>(literal(*logical_and.right).value));

    const auto not_equal = Parser("1 != 2").parse_exp();
    (void)binary(*not_equal, "!=");

    const auto type_test = Parser("value is Type").parse_exp();
    const BinaryExpr& is = binary(*type_test, "is");
    (void)identifier(*is.left, "value");
    (void)identifier(*is.right, "Type");
}

static void test_multiline_delimiters() {
    const auto grouped = Parser("(\n  1 +\n  2\n)").parse_exp();
    (void)binary(*grouped, "+");

    const auto indexed = Parser("values[\n  (1 +\n   2)\n]").parse_exp();
    (void)binary(*index(*indexed).key, "+");

    const auto call_expression = Parser("sum(\n  1, # first argument\r\n  2\n)").parse_exp();
    (void)call(*call_expression, 2);

    const auto function = Parser("fun sum(\n  first,\n  second\n) {\n  return first + second\n}")
                              .parse_statement();
    assert(function->type == StatementType::VarDecl);

    const auto conditional = Parser("if (\n  true\n) {\n  print(1)\n  print(2)\n}").parse_statement();
    const auto& if_statement = static_cast<const IfStatement&>(*conditional);
    assert(if_statement.branches[0].body.size() == 2);

    const auto loop = Parser("while (\n  false\n) {\n  break\n}").parse_statement();
    assert(loop->type == StatementType::While);

    const auto continued = Parser("var result =\n  1 +\n  2").parse_statement();
    const auto& declaration = static_cast<const VarDeclStatement&>(*continued);
    (void)binary(*declaration.values[0], "+");

    const auto assigned = Parser("var left,\n right\n = 1,\n 2").parse_statement();
    const auto& variables = static_cast<const VarDeclStatement&>(*assigned);
    assert(variables.names.size() == 2);
    assert(variables.values.size() == 2);

    const auto member_access = Parser("value.\n name").parse_exp();
    (void)member(*member_access, "name");

    bool expression_end_preserved = false;
    try {
        (void)Parser("var value = 1\n +2").parse_program();
    } catch (const ParseError&) {
        expression_end_preserved = true;
    }
    assert(expression_end_preserved);

    const char* trailing_comma[] = {
        "sum(1,\n)",
        "fun sum(first,\n) { return first }",
    };
    for (const char* source : trailing_comma) {
        bool rejected = false;
        try {
            (void)Parser(source).parse_program();
        } catch (const ParseError&) {
            rejected = true;
        }
        assert(rejected);
    }
}

static void test_errors() {
    bool missing_declaration_name = false;
    try {
        (void)Parser("var = 1").parse_statement();
    } catch (const ParseError& error) {
        missing_declaration_name = error.line() == 1 && error.column() == 5;
    }
    assert(missing_declaration_name);

    bool missing_assignment = false;
    try {
        (void)Parser("value 1").parse_statement();
    } catch (const ParseError& error) {
        missing_assignment = error.line() == 1 && error.column() == 7;
    }
    assert(missing_assignment);

    bool invalid_statement = false;
    try {
        (void)Parser("true = 1").parse_statement();
    } catch (const ParseError& error) {
        invalid_statement = error.line() == 1 && error.column() == 1;
    }
    assert(invalid_statement);

    bool missing_parenthesis = false;
    try {
        (void)Parser("( 1 + 2").parse_exp();
    } catch (const ParseError&) {
        missing_parenthesis = true;
    }
    assert(missing_parenthesis);

    bool trailing_token = false;
    try {
        (void)Parser("1 true").parse_exp();
    } catch (const ParseError& error) {
        trailing_token = error.line() == 1 && error.column() == 3;
    }
    assert(trailing_token);

    bool power_rejected = false;
    try {
        (void)Parser("2 ^ 3").parse_exp();
    } catch (const ParseError& error) {
        power_rejected = error.line() == 1 && error.column() == 3;
    }
    assert(power_rejected);

    bool missing_if_parentheses = false;
    try {
        (void)Parser("if true { print(1) }").parse_statement();
    } catch (const ParseError&) {
        missing_if_parentheses = true;
    }
    assert(missing_if_parentheses);

    bool missing_if_braces = false;
    try {
        (void)Parser("if ( true ) print(1)").parse_statement();
    } catch (const ParseError&) {
        missing_if_braces = true;
    }
    assert(missing_if_braces);

    bool missing_closing_brace = false;
    try {
        (void)Parser("if ( true ) { print(1)").parse_statement();
    } catch (const ParseError&) {
        missing_closing_brace = true;
    }
    assert(missing_closing_brace);

    bool missing_while_parentheses = false;
    try {
        (void)Parser("while true { break }").parse_statement();
    } catch (const ParseError&) {
        missing_while_parentheses = true;
    }
    assert(missing_while_parentheses);

    bool missing_while_braces = false;
    try {
        (void)Parser("while ( true ) break").parse_statement();
    } catch (const ParseError&) {
        missing_while_braces = true;
    }
    assert(missing_while_braces);

    bool missing_for_variable = false;
    try {
        (void)Parser("for (in iterator) {}").parse_statement();
    } catch (const ParseError&) {
        missing_for_variable = true;
    }
    assert(missing_for_variable);

    bool missing_for_in = false;
    try {
        (void)Parser("for (value iterator) {}").parse_statement();
    } catch (const ParseError&) {
        missing_for_in = true;
    }
    assert(missing_for_in);

    bool missing_for_closing_paren = false;
    try {
        (void)Parser("for (value in iterator {}").parse_statement();
    } catch (const ParseError&) {
        missing_for_closing_paren = true;
    }
    assert(missing_for_closing_paren);

    bool missing_for_block = false;
    try {
        (void)Parser("for (value in iterator) print(value)").parse_statement();
    } catch (const ParseError&) {
        missing_for_block = true;
    }
    assert(missing_for_block);

    bool missing_statement_separator = false;
    try {
        (void)Parser("var first = 1 var second = 2").parse_program();
    } catch (const ParseError&) {
        missing_statement_separator = true;
    }
    assert(missing_statement_separator);

    bool missing_function_body = false;
    try {
        (void)Parser("fun add(value) return value").parse_statement();
    } catch (const ParseError&) {
        missing_function_body = true;
    }
    assert(missing_function_body);

    bool missing_parameter_comma = false;
    try {
        (void)Parser("fun add(left right) { return left }").parse_statement();
    } catch (const ParseError&) {
        missing_parameter_comma = true;
    }
    assert(missing_parameter_comma);

    bool new_parentheses_rejected = false;
    try {
        (void)Parser("new Counter()").parse_exp();
    } catch (const ParseError& error) {
        new_parentheses_rejected = std::string(error.what()).find("does not take") != std::string::npos;
    }
    assert(new_parentheses_rejected);

    bool invalid_class_member = false;
    try {
        (void)Parser("class Bad { var value = 1 }").parse_statement();
    } catch (const ParseError&) {
        invalid_class_member = true;
    }
    assert(invalid_class_member);
}

int main() {
    test_precedence();
    test_conditional_precedence();
    test_null_coalescing_precedence();
    test_parentheses_unary_and_number_conversion();
    test_literals();
    test_decoded_literals();
    test_identifier_expression();
    test_object_expression();
    test_array_expression();
    test_variable_declaration();
    test_assignment();
    test_compound_assignment();
    test_call_statement_and_program();
    test_block_statement();
    test_if_statement();
    test_while_statement();
    test_for_statement();
    test_function_definition_and_call();
    test_arrow_functions();
    test_variadic_functions();
    test_yield_statement();
    test_member_access_and_call();
    test_class_new_and_member_assignment();
    test_lua_operator_precedence();
    test_associativity_and_unary();
    test_multiline_delimiters();
    test_errors();
    return 0;
}
