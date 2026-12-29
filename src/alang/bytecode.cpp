#include "alang/bytecode.h"

#include "alang/vm.h"

namespace alang {

const char* op_name(Op op) {
    switch (op) {
        case Op::Move:
            return "Move";
        case Op::LoadConst:
            return "LoadConst";
        case Op::LoadInt:
            return "LoadInt";
        case Op::Add:
            return "Add";
        case Op::Sub:
            return "Sub";
        case Op::Mul:
            return "Mul";
        case Op::Div:
            return "Div";
        case Op::IDiv:
            return "IDiv";
        case Op::Mod:
            return "Mod";
        case Op::BitAnd:
            return "BitAnd";
        case Op::BitOr:
            return "BitOr";
        case Op::BitXor:
            return "BitXor";
        case Op::Shl:
            return "Shl";
        case Op::Shr:
            return "Shr";
        case Op::Positive:
            return "Positive";
        case Op::Negative:
            return "Negative";
        case Op::BitNot:
            return "BitNot";
        case Op::Not:
            return "Not";
        case Op::GetMember:
            return "GetMember";
        case Op::GetMemberConst:
            return "GetMemberConst";
        case Op::SetMember:
            return "SetMember";
        case Op::SetField:
            return "SetField";
        case Op::CallMember:
            return "CallMember";
        case Op::CallMemberVararg:
            return "CallMemberVararg";
        case Op::Eq:
            return "Eq";
        case Op::Ne:
            return "Ne";
        case Op::Lt:
            return "Lt";
        case Op::Le:
            return "Le";
        case Op::Gt:
            return "Gt";
        case Op::Ge:
            return "Ge";
        case Op::Is:
            return "Is";
        case Op::Jump:
            return "Jump";
        case Op::TestFalse:
            return "TestFalse";
        case Op::TestTrue:
            return "TestTrue";
        case Op::TestNotNull:
            return "TestNotNull";
        case Op::MakeClosure:
            return "MakeClosure";
        case Op::MakeClass:
            return "MakeClass";
        case Op::SetClassBase:
            return "SetClassBase";
        case Op::NewObject:
            return "NewObject";
        case Op::MakePlainObject:
            return "MakePlainObject";
        case Op::MakeArray:
            return "MakeArray";
        case Op::ArrayAppend:
            return "ArrayAppend";
        case Op::GetUpvalue:
            return "GetUpvalue";
        case Op::SetUpvalue:
            return "SetUpvalue";
        case Op::CloseUpvalues:
            return "CloseUpvalues";
        case Op::GetGlobal:
            return "GetGlobal";
        case Op::GetGlobalConst:
            return "GetGlobalConst";
        case Op::GetVararg:
            return "GetVararg";
        case Op::Call:
            return "Call";
        case Op::CallValue:
            return "CallValue";
        case Op::CallValueVararg:
            return "CallValueVararg";
        case Op::PrepareIterator:
            return "PrepareIterator";
        case Op::CallIterator:
            return "CallIterator";
        case Op::TestNoResults:
            return "TestNoResults";
        case Op::AdjustResults:
            return "AdjustResults";
        case Op::Ret:
            return "Ret";
        case Op::ReturnValue:
            return "ReturnValue";
        case Op::ReturnVararg:
            return "ReturnVararg";
        case Op::ReturnCall:
            return "ReturnCall";
        case Op::CallValueResults:
            return "CallValueResults";
        case Op::CallMemberResults:
            return "CallMemberResults";
        case Op::YieldValue:
            return "YieldValue";
        case Op::YieldVararg:
            return "YieldVararg";
        case Op::AddI:
            return "AddI";
        case Op::ModI:
            return "ModI";
        case Op::TestEqInt:
            return "TestEqInt";
        case Op::TestLtIntK:
            return "TestLtIntK";
        case Op::AddInt:
            return "AddInt";
        case Op::SubInt:
            return "SubInt";
        case Op::TestCompare:
            return "TestCompare";
    }
    return "?";
}

static void dump_function(const RuntimeFunctionPrototype& prototype, std::size_t function, std::FILE* output) {
    std::fprintf(output, "\n=== P%zu constants (%zu) ===\n", function, prototype.constant_count);
    for (std::size_t i = 0; i < prototype.constant_count; ++i) {
        const RuntimeStringLiteral* literal = prototype.constant_strings[i];
        const std::string text = literal != nullptr ? "\"" + std::string(literal->view()) + "\""
                                                    : value_text(prototype.constants[i]);
        std::fprintf(output, "K%-3zu %s\n", i, text.c_str());
    }

    std::fprintf(output, "\n=== P%zu bytecode (%zu instructions) ===\n", function, prototype.code_size);
    for (std::size_t pc = 0; pc < prototype.code_size; ++pc) {
        const Instruction instruction = prototype.code[pc];
        const Op op = GET_OP(instruction);
        const int a = GET_A(instruction);
        const int b = GET_B(instruction);
        const int c = GET_C(instruction);
        const int bx = GET_Bx(instruction);
        const int ax = GET_Ax(instruction);
        const unsigned line = pc < prototype.line_count ? prototype.lines[pc] : 0;
        std::fprintf(output, "%04zu  %08X  line=%-5u %-17s ", pc, static_cast<unsigned>(instruction), line,
            op_name(op));

        switch (op) {
            case Op::Move:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::LoadConst:
                std::fprintf(output, "r%d, K%d", a, bx);
                break;
            case Op::LoadInt:
                std::fprintf(output, "r%d, %d", a, bx);
                break;
            case Op::AddI:
            case Op::ModI:
                std::fprintf(output, "r%d, r%d, %d", a, b, c);
                break;
            case Op::Add:
            case Op::Sub:
            case Op::AddInt:
            case Op::SubInt:
            case Op::Mul:
            case Op::Div:
            case Op::IDiv:
            case Op::Mod:
            case Op::BitAnd:
            case Op::BitOr:
            case Op::BitXor:
            case Op::Shl:
            case Op::Shr:
            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge:
            case Op::Is:
                if (GET_K(instruction))
                    std::fprintf(output, "r%d, r%d, #%d", a, b, c);
                else
                    std::fprintf(output, "r%d, r%d, r%d", a, b, c);
                break;
            case Op::TestCompare: {
                static constexpr const char* names[] = {"==", "!=", "<", "<=", ">", ">="};
                std::fprintf(output, "r%d %s %s%d, jump-if-%s", b, names[a % 6], GET_K(instruction) ? "#" : "r",
                    c, a >= 6 ? "true" : "false");
                break;
            }
            case Op::Positive:
            case Op::Negative:
            case Op::BitNot:
            case Op::Not:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::GetMember:
                std::fprintf(output, "r%d, r%d, name=r%d", a, b, c);
                break;
            case Op::GetMemberConst:
                std::fprintf(output, "r%d, K%d", a, bx);
                break;
            case Op::SetMember:
                std::fprintf(output, "r%d, r%d, name=r%d", a, b, c);
                break;
            case Op::SetField:
                std::fprintf(output, "r%d, r%d, key=r%d", a, b, c);
                break;
            case Op::CallMember:
                std::fprintf(output, "base=r%d, name=%c%d, nargs=%d", a, GET_K(instruction) ? 'K' : 'r', b, c);
                break;
            case Op::CallMemberVararg:
                std::fprintf(output, "base=r%d, name=%c%d, fixed=%d", a, GET_K(instruction) ? 'K' : 'r', b, c);
                break;
            case Op::Jump:
                std::fprintf(output, "%d", ax);
                break;
            case Op::TestFalse:
            case Op::TestTrue:
            case Op::TestNotNull:
                std::fprintf(output, "r%d", a);
                break;
            case Op::TestEqInt:
                std::fprintf(output, "r%d, %d", a, bx);
                break;
            case Op::TestLtIntK:
                std::fprintf(output, "r%d, K%d", a, bx);
                break;
            case Op::MakeClosure:
                std::fprintf(output, "r%d, P%d", a, bx);
                break;
            case Op::MakeClass:
                std::fprintf(output, "r%d, C%d", a, bx);
                break;
            case Op::SetClassBase:
            case Op::NewObject:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::MakePlainObject:
            case Op::MakeArray:
                std::fprintf(output, "r%d", a);
                break;
            case Op::ArrayAppend:
                std::fprintf(output, "r%d, r%d", a, b);
                break;
            case Op::GetUpvalue:
                std::fprintf(output, "r%d, U%d", a, b);
                break;
            case Op::SetUpvalue:
                std::fprintf(output, "U%d, r%d", a, b);
                break;
            case Op::CloseUpvalues:
                std::fprintf(output, "r%d+", a);
                break;
            case Op::GetGlobal:
                std::fprintf(output, "r%d, name=r%d", a, b);
                break;
            case Op::GetGlobalConst:
                std::fprintf(output, "r%d, K%d", a, bx);
                break;
            case Op::GetVararg:
                std::fprintf(output, "r%d, vararg[%d]", a, b);
                break;
            case Op::Call:
                std::fprintf(output, "nargs=%d, target=%d", a, bx);
                break;
            case Op::CallValue:
                std::fprintf(output, "base=r%d, function=r%d, nargs=%d", a, b, c);
                break;
            case Op::CallValueVararg:
                std::fprintf(output, "base=r%d, function=r%d, fixed=%d", a, b, c);
                break;
            case Op::CallValueResults:
                std::fprintf(output, "function=r%d, args=r%d..top", a, a + 1);
                break;
            case Op::CallMemberResults:
                std::fprintf(output, "result=r%d, receiver=r%d, name=K%d, args=r%d..top", a, a + 1, bx, a + 2);
                break;
            case Op::PrepareIterator:
                std::fprintf(output, "iterator=r%d, callable=r%d", a, b);
                break;
            case Op::CallIterator:
                std::fprintf(output, "base=r%d, iterator=r%d, callable=r%d", a, b, c);
                break;
            case Op::TestNoResults:
                std::fprintf(output, "base=r%d", a);
                break;
            case Op::AdjustResults:
                std::fprintf(output, "base=r%d, count=%d", a, b);
                break;
            case Op::Ret:
                std::fprintf(output, "nret=%d", a);
                break;
            case Op::ReturnValue:
            case Op::ReturnVararg:
            case Op::YieldValue:
            case Op::YieldVararg:
                std::fprintf(output, "base=r%d, count=%d", a, b);
                break;
            case Op::ReturnCall:
                std::fprintf(output, "base=r%d, fixed=%d", a, b);
                break;
        }
        std::fputc('\n', output);
    }
}

void dump_bytecode(const CompiledUnit& unit, std::FILE* output) {
    std::fprintf(output, "=== source %s ===\n", unit.source_name[0] == '\0' ? "<unknown>" : unit.source_name);
    std::fprintf(output, "=== function prototypes (%zu) ===\n", unit.function_prototype_count);
    for (std::size_t i = 0; i < unit.function_prototype_count; ++i) {
        const RuntimeFunctionPrototype& prototype = unit.function_prototypes[i];
        const char* name = prototype.name[0] == '\0' ? (i == 0 ? "<chunk>" : "<anonymous>") : prototype.name;
        std::fprintf(output, "P%-3zu name=%s entry=%llu arity=%zu stack=%zu variadic=%s upvalues=%zu code=%zu", i, name,
            static_cast<unsigned long long>(prototype.entry), prototype.arity, prototype.stack_size,
            prototype.variadic ? "true" : "false", prototype.upvalue_count, prototype.code_size);
        for (std::size_t j = 0; j < prototype.upvalue_count; ++j) {
            const RuntimeUpvalueDescriptor& upvalue = prototype.upvalues[j];
            std::fprintf(output, " [%s:%u:%s]", upvalue.from_local ? "local" : "upvalue",
                static_cast<unsigned>(upvalue.index), upvalue.name[0] == '\0' ? "?" : upvalue.name);
        }
        std::fputc('\n', output);
    }

    std::fprintf(output, "\n=== class prototypes (%zu) ===\n", unit.class_prototype_count);
    for (std::size_t i = 0; i < unit.class_prototype_count; ++i) {
        const RuntimeClassPrototype& prototype = unit.class_prototypes[i];
        std::fprintf(output, "C%-3zu name=%s methods=%zu\n", i, prototype.name, prototype.method_count);
        for (std::size_t j = 0; j < prototype.method_count; ++j) {
            const RuntimeClassMethodPrototype& method = prototype.methods[j];
            std::fprintf(output, "      method %s prototype=%zu\n", method.name, method.function_prototype);
        }
    }

    for (std::size_t i = 0; i < unit.function_prototype_count; ++i) {
        dump_function(unit.function_prototypes[i], i, output);
    }
    std::fputc('\n', output);
}

void dump_bytecode(const VM& vm, std::FILE* output) {
    std::fprintf(output, "=== globals (%zu) ===\n", vm.globals.size());
    for (const auto& global : vm.globals) {
        const std::string name = print_text(global.first);
        const std::string value = value_text(global.second);
        std::fprintf(output, "%s = %s\n", name.c_str(), value.c_str());
    }

    const CompiledUnit* unit = nullptr;
    for (auto it = vm.current_thread()->stack.rbegin(); it != vm.current_thread()->stack.rend(); ++it) {
        if (it->is_bytecode_function()) {
            unit = it->as_closure()->unit;
            break;
        }
    }
    if (unit != nullptr) {
        std::fputc('\n', output);
        dump_bytecode(*unit, output);
    }
}

} // namespace alang
