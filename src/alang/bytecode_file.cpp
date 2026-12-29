#include "alang/bytecode_file.h"
#include "alang/vm.h"

#include <array>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace alang {
namespace {

constexpr char MAGIC[] = {static_cast<char>(0xFF), static_cast<char>(0xFE), static_cast<char>(0xFD),
    static_cast<char>(0xFC), 'A', 'L', 'A', 'N', 'G', 'B', 'C', '\0'};
constexpr std::uint32_t FORMAT_VERSION = 2;
constexpr std::size_t MAX_FILE_SIZE = 256 * 1024 * 1024;
static_assert(sizeof(double) == sizeof(std::uint64_t) && std::numeric_limits<double>::is_iec559,
    "bytecode files require IEEE 754 binary64 doubles");

[[noreturn]] void bad_file(const char* reason) {
    throw std::runtime_error(std::string("invalid alang bytecode: ") + reason);
}

std::uint64_t checksum(const std::uint8_t* data, std::size_t count) noexcept {
    std::uint64_t result = UINT64_C(14695981039346656037);
    for (std::size_t i = 0; i < count; ++i) {
        result = (result ^ data[i]) * UINT64_C(1099511628211);
    }
    return result;
}

void check_filename(std::string_view filename) {
    if (filename.find('\0') != std::string_view::npos) {
        throw std::invalid_argument("bytecode file name contains a null byte");
    }
}

class Writer {
public:
    std::vector<std::uint8_t> bytes;

    void raw(const void* data, std::size_t count) {
        if (count == 0)
            return;
        if (count > MAX_FILE_SIZE - bytes.size()) {
            throw std::runtime_error("bytecode file exceeds 256 MiB");
        }
        const auto* first = static_cast<const std::uint8_t*>(data);
        bytes.insert(bytes.end(), first, first + count);
    }

    void u8(std::uint8_t value) { raw(&value, 1); }
    void u16(std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value));
        u8(static_cast<std::uint8_t>(value >> 8));
    }
    void u32(std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }
    void u64(std::uint64_t value) {
        for (int shift = 0; shift < 64; shift += 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }
    void count(std::size_t value) {
        if (value > std::numeric_limits<std::uint32_t>::max()) {
            throw std::runtime_error("bytecode table is too large");
        }
        u32(static_cast<std::uint32_t>(value));
    }
    void string(std::string_view value) {
        count(value.size());
        raw(value.data(), value.size());
    }
    void name(const char* value) { string(value == nullptr ? std::string_view{} : std::string_view(value)); }
};

class Reader {
public:
    explicit Reader(const std::vector<std::uint8_t>& source) : bytes(source) {}

    std::size_t remaining() const { return bytes.size() - position; }

    const std::uint8_t* raw(std::size_t count) {
        if (count > remaining()) {
            bad_file("truncated data");
        }
        const std::uint8_t* result = bytes.data() + position;
        position += count;
        return result;
    }
    std::uint8_t u8() { return *raw(1); }
    std::uint16_t u16() {
        std::uint16_t result = u8();
        return static_cast<std::uint16_t>(result | (static_cast<std::uint16_t>(u8()) << 8));
    }
    std::uint32_t u32() {
        std::uint32_t result = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            result |= static_cast<std::uint32_t>(u8()) << shift;
        }
        return result;
    }
    std::uint64_t u64() {
        std::uint64_t result = 0;
        for (int shift = 0; shift < 64; shift += 8) {
            result |= static_cast<std::uint64_t>(u8()) << shift;
        }
        return result;
    }
    std::size_t count(std::size_t minimum_bytes, std::size_t maximum) {
        const std::uint32_t value = u32();
        if (value > maximum || value > remaining() / minimum_bytes) {
            bad_file("invalid table length");
        }
        return value;
    }
    std::string_view string() {
        const std::uint32_t length = u32();
        const auto* data = raw(length);
        return {reinterpret_cast<const char*>(data), length};
    }
    std::string_view name() {
        const std::string_view result = string();
        if (result.find('\0') != std::string_view::npos) {
            bad_file("null byte in name");
        }
        return result;
    }
    void verify_checksum() {
        if (remaining() != sizeof(std::uint64_t)) {
            bad_file("trailing data or missing checksum");
        }
        const std::uint64_t expected = checksum(bytes.data(), bytes.size() - sizeof(std::uint64_t));
        if (u64() != expected) {
            bad_file("checksum mismatch");
        }
    }

private:
    const std::vector<std::uint8_t>& bytes;
    std::size_t position{0};
};

std::vector<std::uint8_t> read_file(std::string_view filename) {
    check_filename(filename);
    const std::string path(filename);
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        throw std::runtime_error("cannot open bytecode file '" + path + "'");
    }
    std::vector<std::uint8_t> bytes;
    std::array<std::uint8_t, 4096> buffer{};
    try {
        for (;;) {
            const std::size_t amount = std::fread(buffer.data(), 1, buffer.size(), file);
            if (amount > MAX_FILE_SIZE - bytes.size()) {
                bad_file("file exceeds 256 MiB");
            }
            bytes.insert(bytes.end(), buffer.data(), buffer.data() + amount);
            if (amount != buffer.size()) {
                if (std::ferror(file) != 0) {
                    throw std::runtime_error("cannot read bytecode file '" + path + "'");
                }
                break;
            }
        }
    } catch (...) {
        std::fclose(file);
        throw;
    }
    if (std::fclose(file) != 0) {
        throw std::runtime_error("cannot close bytecode file '" + path + "'");
    }
    return bytes;
}

void write_file(std::string_view filename, const std::vector<std::uint8_t>& bytes) {
    check_filename(filename);
    const std::string path(filename);
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        throw std::runtime_error("cannot create bytecode file '" + path + "'");
    }
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    const bool closed = std::fclose(file) == 0;
    if (!written || !closed) {
        throw std::runtime_error("cannot write bytecode file '" + path + "'");
    }
}

void write_constant(Writer& writer, const RuntimeFunctionPrototype& function, std::size_t index) {
    const RuntimeStringLiteral* literal = function.constant_strings[index];
    if (literal != nullptr) {
        writer.u8(4);
        writer.string(literal->view());
        return;
    }
    const Value& value = function.constants[index];
    if (value.is_null()) {
        writer.u8(0);
    } else if (value.is_bool()) {
        writer.u8(1);
        writer.u8(value.as_bool() ? 1 : 0);
    } else if (value.is_int()) {
        writer.u8(2);
        writer.u64(static_cast<std::uint64_t>(value.as_int()));
    } else if (value.is_float()) {
        writer.u8(3);
        std::uint64_t bits;
        const double number = value.as_float();
        std::memcpy(&bits, &number, sizeof(bits));
        writer.u64(bits);
    } else if (value.is_string()) {
        writer.u8(4);
        writer.string(value.as_string_view());
    } else {
        throw std::runtime_error("cannot serialize a pointer-valued bytecode constant");
    }
}

void write_unit(Writer& writer, const CompiledUnit& unit) {
    writer.raw(MAGIC, sizeof(MAGIC));
    writer.u32(FORMAT_VERSION);
    writer.u32(static_cast<std::uint32_t>(Op::ArrayAppend) + 1);
    writer.name(unit.source_name);
    writer.count(unit.function_prototype_count);
    writer.count(unit.class_prototype_count);
    for (std::size_t i = 0; i < unit.function_prototype_count; ++i) {
        const RuntimeFunctionPrototype& function = unit.function_prototypes[i];
        writer.name(function.name);
        writer.u64(function.entry);
        writer.count(function.arity);
        writer.count(function.stack_size);
        writer.u8(function.variadic ? 1 : 0);
        writer.count(function.upvalue_count);
        writer.count(function.code_size);
        writer.count(function.line_count);
        writer.count(function.local_count);
        writer.count(function.constant_count);
        for (std::size_t j = 0; j < function.upvalue_count; ++j) {
            const RuntimeUpvalueDescriptor& upvalue = function.upvalues[j];
            writer.u8(upvalue.from_local ? 1 : 0);
            writer.u16(upvalue.index);
            writer.name(upvalue.name);
        }
        for (std::size_t j = 0; j < function.code_size; ++j) {
            writer.u32(function.code[j]);
        }
        for (std::size_t j = 0; j < function.line_count; ++j) {
            writer.u32(function.lines[j]);
        }
        for (std::size_t j = 0; j < function.local_count; ++j) {
            const RuntimeLocalDebugInfo& local = function.locals[j];
            writer.name(local.name);
            writer.u32(local.slot);
            writer.u32(local.start_pc);
            writer.u32(local.end_pc);
            writer.u32(local.scope_depth);
        }
        for (std::size_t j = 0; j < function.constant_count; ++j) {
            write_constant(writer, function, j);
        }
    }
    for (std::size_t i = 0; i < unit.class_prototype_count; ++i) {
        const RuntimeClassPrototype& class_value = unit.class_prototypes[i];
        writer.name(class_value.name);
        writer.count(class_value.method_count);
        for (std::size_t j = 0; j < class_value.method_count; ++j) {
            writer.name(class_value.methods[j].name);
            writer.count(class_value.methods[j].function_prototype);
        }
    }
}

Value read_constant(Reader& reader, VM& vm) {
    switch (reader.u8()) {
        case 0:
            return Value::null();
        case 1: {
            const std::uint8_t value = reader.u8();
            if (value > 1)
                bad_file("invalid boolean constant");
            return Value(value != 0);
        }
        case 2: {
            const std::uint64_t bits = reader.u64();
            std::int64_t value;
            std::memcpy(&value, &bits, sizeof(value));
            return Value(value);
        }
        case 3: {
            const std::uint64_t bits = reader.u64();
            double value;
            std::memcpy(&value, &bits, sizeof(value));
            return Value(value);
        }
        case 4:
            return vm.make_string(reader.string());
        default:
            bad_file("invalid constant type");
    }
}

std::uint32_t read_unit(Reader& reader, VM& vm, CompiledUnitBuilder& unit) {
    if (std::memcmp(reader.raw(sizeof(MAGIC)), MAGIC, sizeof(MAGIC)) != 0) {
        bad_file("wrong magic");
    }
    const std::uint32_t format = reader.u32();
    const std::uint32_t opcode_count = reader.u32();
    if (format != FORMAT_VERSION || (opcode_count != static_cast<std::uint32_t>(Op::ArrayAppend) + 1 &&
                                        opcode_count != static_cast<std::uint32_t>(Op::YieldVararg) + 1 &&
                                        opcode_count != static_cast<std::uint32_t>(Op::SubInt) + 1 &&
                                        opcode_count != static_cast<std::uint32_t>(Op::TestCompare) + 1 &&
                                        opcode_count != static_cast<std::uint32_t>(Op::ReturnCall) + 1 &&
                                        opcode_count != static_cast<std::uint32_t>(Op::CallMemberResults) + 1 &&
                                        opcode_count != static_cast<std::uint32_t>(Op::TestNotNull) + 1)) {
        bad_file("unsupported version or instruction set");
    }
    unit.source_name = vm.make_string_value(reader.name());
    const std::size_t function_count = reader.count(41, MASK_Bx + 1);
    const std::size_t class_count = reader.count(8, MASK_Bx + 1);
    if (function_count == 0) {
        bad_file("missing chunk function");
    }
    unit.function_prototypes.resize(function_count);
    for (FunctionPrototype& function : unit.function_prototypes) {
        function.name = vm.make_string_value(reader.name());
        function.entry = reader.u64();
        function.arity = reader.u32();
        function.stack_size = reader.u32();
        const std::uint8_t variadic = reader.u8();
        if (variadic > 1)
            bad_file("invalid variadic flag");
        function.variadic = variadic != 0;
        const std::size_t upvalues = reader.count(7, MASK_B + 1);
        const std::size_t code = reader.count(4, MASK_Ax);
        const std::size_t lines = reader.count(4, MASK_Ax);
        const std::size_t locals = reader.count(20, MAX_FILE_SIZE / 20);
        const std::size_t constants = reader.count(1, MASK_Bx + 1);
        function.upvalues.reserve(upvalues);
        function.code.reserve(code);
        function.lines.reserve(lines);
        function.locals.reserve(locals);
        function.constants.reserve(constants);
        for (std::size_t j = 0; j < upvalues; ++j) {
            const std::uint8_t from_local = reader.u8();
            if (from_local > 1)
                bad_file("invalid upvalue flag");
            const std::uint16_t index = reader.u16();
            function.upvalues.push_back({from_local != 0, index, vm.make_string_value(reader.name())});
        }
        for (std::size_t j = 0; j < code; ++j)
            function.code.push_back(reader.u32());
        for (std::size_t j = 0; j < lines; ++j)
            function.lines.push_back(reader.u32());
        for (std::size_t j = 0; j < locals; ++j) {
            LocalDebugInfo local;
            local.name = vm.make_string_value(reader.name());
            local.slot = reader.u32();
            local.start_pc = reader.u32();
            local.end_pc = reader.u32();
            local.scope_depth = reader.u32();
            function.locals.push_back(local);
        }
        for (std::size_t j = 0; j < constants; ++j)
            function.constants.push_back(read_constant(reader, vm));
    }
    unit.class_prototypes.reserve(class_count);
    for (std::size_t i = 0; i < class_count; ++i) {
        ClassPrototype& class_value = unit.class_prototypes.emplace_back();
        class_value.name = vm.make_string_value(reader.name());
        const std::size_t method_count = reader.count(8, MASK_Bx + 1);
        class_value.methods.reserve(method_count);
        for (std::size_t j = 0; j < method_count; ++j) {
            const StringValue name = vm.make_string_value(reader.name());
            class_value.methods.push_back({name, reader.u32()});
        }
    }
    reader.verify_checksum();
    return opcode_count;
}

void validate_unit(const CompiledUnitBuilder& unit, std::uint32_t opcode_count) {
    if (!unit.function_prototypes.front().upvalues.empty())
        bad_file("chunk has upvalues");
    if (unit.function_prototypes.front().entry != 0)
        bad_file("chunk entry must be zero");
    for (const ClassPrototype& class_value : unit.class_prototypes) {
        for (const ClassMethodPrototype& method : class_value.methods) {
            if (method.function_prototype >= unit.function_prototypes.size())
                bad_file("invalid method prototype");
        }
    }
    for (const FunctionPrototype& function : unit.function_prototypes) {
        const std::size_t size = function.stack_size;
        const std::size_t code_size = function.code.size();
        if (size > MASK_A + 1 || function.arity > size || code_size == 0 || function.entry >= code_size ||
            (!function.lines.empty() && function.lines.size() != code_size)) {
            bad_file("invalid function layout");
        }
        for (const LocalDebugInfo& local : function.locals) {
            if (local.slot >= size || local.start_pc > local.end_pc || local.end_pc > code_size) {
                bad_file("invalid local debug range");
            }
        }
        const auto reg = [&](int index) {
            if (static_cast<std::size_t>(index) >= size)
                bad_file("register out of range");
        };
        const auto range = [&](int start, int count) {
            if (static_cast<std::size_t>(start) + static_cast<std::size_t>(count) > size) {
                bad_file("register range out of bounds");
            }
        };
        const auto captures = [&](std::size_t prototype_index) {
            if (prototype_index >= unit.function_prototypes.size())
                bad_file("invalid function prototype");
            for (const UpvalueDescriptor& upvalue : unit.function_prototypes[prototype_index].upvalues) {
                if (upvalue.from_local) {
                    reg(upvalue.index);
                } else if (upvalue.index >= function.upvalues.size()) {
                    bad_file("invalid enclosing upvalue");
                }
            }
        };
        for (std::size_t pc = 0; pc < code_size; ++pc) {
            const Instruction instruction = function.code[pc];
            const Op op = GET_OP(instruction);
            if (static_cast<std::uint32_t>(op) >= opcode_count)
                bad_file("opcode out of range");
            const int a = GET_A(instruction);
            const int b = GET_B(instruction);
            const int c = GET_C(instruction);
            const int bx = GET_Bx(instruction);
            // Jump uses iAx, where bit 24 is part of the target, not K.
            const bool immediate_c = GET_K(instruction);
            const bool supports_immediate_c =
                (op >= Op::Add && op <= Op::Shr) || (op >= Op::Eq && op <= Op::Ge) || op == Op::TestCompare;
            if (op != Op::Jump && immediate_c && !supports_immediate_c && op != Op::CallMember &&
                op != Op::CallMemberVararg)
                bad_file("unsupported K bit");
            switch (op) {
                case Op::Move:
                    reg(a);
                    reg(b);
                    break;
                case Op::LoadConst:
                case Op::GetMemberConst:
                case Op::GetGlobalConst:
                    reg(a);
                    if (static_cast<std::size_t>(bx) >= function.constants.size())
                        bad_file("constant out of range");
                    if (op != Op::LoadConst && !function.constants[bx].is_string()) {
                        bad_file("member or global name is not a string");
                    }
                    break;
                case Op::LoadInt:
                    reg(a);
                    break;
                case Op::AddI:
                case Op::ModI:
                    reg(a);
                    reg(b);
                    break;
                case Op::TestEqInt:
                    reg(a);
                    if (pc + 2 >= code_size || GET_OP(function.code[pc + 1]) != Op::Jump)
                        bad_file("test must be followed by jump and continuation");
                    break;
                case Op::TestLtIntK:
                    reg(a);
                    if (static_cast<std::size_t>(bx) >= function.constants.size() || !function.constants[bx].is_int())
                        bad_file("integer bound constant required");
                    if (pc + 2 >= code_size || GET_OP(function.code[pc + 1]) != Op::Jump)
                        bad_file("test must be followed by jump and continuation");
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
                case Op::GetMember:
                case Op::Eq:
                case Op::Ne:
                case Op::Lt:
                case Op::Le:
                case Op::Gt:
                case Op::Ge:
                case Op::Is:
                    reg(a);
                    reg(b);
                    if (!immediate_c)
                        reg(c);
                    break;
                case Op::TestCompare:
                    if (a >= 12)
                        bad_file("invalid comparison test");
                    reg(b);
                    if (!immediate_c)
                        reg(c);
                    if (pc + 2 >= code_size || GET_OP(function.code[pc + 1]) != Op::Jump)
                        bad_file("test must be followed by jump and continuation");
                    break;
                case Op::Positive:
                case Op::Negative:
                case Op::BitNot:
                case Op::Not:
                case Op::NewObject:
                case Op::SetClassBase:
                case Op::GetGlobal:
                case Op::PrepareIterator:
                case Op::ArrayAppend:
                    reg(a);
                    reg(b);
                    break;
                case Op::SetMember:
                case Op::SetField:
                case Op::CallIterator:
                    reg(a);
                    reg(b);
                    reg(c);
                    break;
                case Op::CallMember:
                case Op::CallMemberVararg:
                    reg(a);
                    if (immediate_c) {
                        if (static_cast<std::size_t>(b) >= function.constants.size() ||
                            !function.constants[b].is_string()) {
                            bad_file("member name constant must be a string");
                        }
                    } else {
                        reg(b);
                    }
                    range(a + 1, c);
                    break;
                case Op::Jump:
                    if (static_cast<std::size_t>(GET_Ax(instruction)) >= code_size)
                        bad_file("jump out of range");
                    break;
                case Op::TestFalse:
                case Op::TestTrue:
                case Op::TestNotNull:
                case Op::TestNoResults:
                    if (op == Op::TestNoResults)
                        range(a, 0);
                    else
                        reg(a);
                    if (pc + 2 >= code_size || GET_OP(function.code[pc + 1]) != Op::Jump) {
                        bad_file("test must be followed by jump and continuation");
                    }
                    break;
                case Op::MakeClosure:
                    reg(a);
                    captures(bx);
                    break;
                case Op::MakeClass:
                    reg(a);
                    if (static_cast<std::size_t>(bx) >= unit.class_prototypes.size())
                        bad_file("class out of range");
                    for (const ClassMethodPrototype& method : unit.class_prototypes[bx].methods) {
                        captures(method.function_prototype);
                    }
                    break;
                case Op::MakePlainObject:
                case Op::MakeArray:
                    reg(a);
                    break;
                case Op::GetUpvalue:
                    reg(a);
                    if (static_cast<std::size_t>(b) >= function.upvalues.size())
                        bad_file("upvalue out of range");
                    break;
                case Op::SetUpvalue:
                    reg(b);
                    if (static_cast<std::size_t>(a) >= function.upvalues.size())
                        bad_file("upvalue out of range");
                    break;
                case Op::CloseUpvalues:
                    range(a, 0);
                    break;
                case Op::GetVararg:
                    reg(a);
                    break;
                case Op::Call:
                    if (static_cast<std::size_t>(bx) >= code_size)
                        bad_file("call target out of range");
                    break;
                case Op::CallValue:
                case Op::CallValueVararg:
                    reg(a);
                    reg(b);
                    range(a, c);
                    break;
                case Op::CallValueResults:
                    reg(a);
                    break;
                case Op::CallMemberResults:
                    reg(a + 1);
                    if (static_cast<std::size_t>(bx) >= function.constants.size() ||
                        !function.constants[bx].is_string()) {
                        bad_file("member name is not a string");
                    }
                    break;
                case Op::AdjustResults:
                    range(a, b);
                    break;
                case Op::Ret:
                    range(0, a);
                    break;
                case Op::ReturnValue:
                case Op::ReturnVararg:
                case Op::YieldValue:
                case Op::YieldVararg:
                    range(a, b);
                    break;
                case Op::ReturnCall:
                    reg(a + b);
                    break;
                default:
                    bad_file("unknown opcode");
            }
        }
        const Op last = GET_OP(function.code.back());
        if (last != Op::Ret && last != Op::ReturnValue && last != Op::ReturnVararg && last != Op::ReturnCall) {
            bad_file("function does not end with return");
        }
    }
}

} // namespace

bool is_bytecode_file(std::string_view filename) {
    check_filename(filename);
    const std::string path(filename);
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        throw std::runtime_error("cannot open file '" + path + "'");
    }
    const int first = std::fgetc(file);
    const bool failed = std::ferror(file) != 0;
    const bool closed = std::fclose(file) == 0;
    if (failed || !closed) {
        throw std::runtime_error("cannot read file '" + path + "'");
    }
    return first == 0xFF;
}

void VM::save_bytecode_file(int chunk_slot, std::string_view filename) {
    const Value& value = current_thread()->stack.at(chunk_slot);
    if (!value.is_bytecode_function() || value.as_closure()->function != 0 || value.as_closure()->upvalue_count != 0 ||
        value.as_closure()->entry != 0) {
        throw std::invalid_argument("bytecode export requires a compiled chunk closure");
    }
    Writer writer;
    write_unit(writer, *value.as_closure()->unit);
    writer.u64(checksum(writer.bytes.data(), writer.bytes.size()));
    write_file(filename, writer.bytes);
}

int VM::load_bytecode_file(std::string_view filename) {
    const std::vector<std::uint8_t> bytes = read_file(filename);
    Reader reader(bytes);
    CompiledUnitBuilder builder;
    const CompiledUnitBuilder* previous = compiling_unit;
    compiling_unit = &builder;
    try {
        const std::uint32_t opcode_count = read_unit(reader, *this, builder);
        validate_unit(builder, opcode_count);
        CompiledUnit* compiled = pack_compiled_unit(builder);
        auto root = gc.root(compiled);
        const int slot = push_compiled_closure(compiled, 0);
        compiling_unit = previous;
        return slot;
    } catch (...) {
        compiling_unit = previous;
        throw;
    }
}

} // namespace alang
