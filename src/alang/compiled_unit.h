#pragma once

#include "alang/bytecode.h"
#include "alang/value.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace alang {

// Mutable compiler input. The builder itself is not managed by GC.
struct UpvalueDescriptor {
    bool from_local;
    std::uint16_t index;
    StringValue name;
};

struct LocalDebugInfo {
    StringValue name;
    std::uint32_t slot{0};
    std::uint32_t start_pc{0};
    std::uint32_t end_pc{0};
    std::uint32_t scope_depth{0};
};

struct FunctionPrototype {
    StringValue name;
    std::uint64_t entry{0};
    std::size_t arity{0};
    std::size_t stack_size{static_cast<std::size_t>(MASK_A) + 1};
    std::vector<UpvalueDescriptor> upvalues;
    bool variadic{false};
    std::vector<Instruction> code;
    std::vector<std::uint32_t> lines;
    std::vector<LocalDebugInfo> locals;
    std::vector<Value> constants;
};

struct ClassMethodPrototype {
    StringValue name;
    std::size_t function_prototype;
};

struct ClassPrototype {
    StringValue name;
    std::vector<ClassMethodPrototype> methods;
};

struct CompiledUnitBuilder {
    StringValue source_name;
    std::deque<FunctionPrototype> function_prototypes;
    std::vector<ClassPrototype> class_prototypes;

    CompiledUnitBuilder() : function_prototypes(1) {}
    void trace(GarbageCollector& collector) const;
};

// Runtime descriptors contain only pointers into the packed GC allocation,
// sizes and scalar values. No vector or StringValue survives compilation.
struct RuntimeUpvalueDescriptor {
    bool from_local;
    std::uint16_t index;
    const char* name;
};

struct RuntimeLocalDebugInfo {
    const char* name;
    std::uint32_t slot;
    std::uint32_t start_pc;
    std::uint32_t end_pc;
    std::uint32_t scope_depth;
};

struct RuntimeStringLiteral {
    std::size_t length;
    char data[1];

    std::string_view view() const noexcept { return {data, length}; }
};

struct RuntimeFunctionPrototype {
    const char* name;
    std::uint64_t entry;
    std::size_t arity;
    std::size_t stack_size;
    bool variadic;
    const RuntimeUpvalueDescriptor* upvalues;
    std::size_t upvalue_count;
    const Instruction* code;
    std::size_t code_size;
    const std::uint32_t* lines;
    std::size_t line_count;
    const RuntimeLocalDebugInfo* locals;
    std::size_t local_count;
    const Value* constants;
    std::size_t constant_count;
    const RuntimeStringLiteral* const* constant_strings;
    // Runtime-only hashes parallel to constants; bytecode files store no hashes.
    const std::size_t* constant_hashes;
    Object** promoted_strings;
};

struct RuntimeClassMethodPrototype {
    const char* name;
    std::size_t function_prototype;
};

struct RuntimeClassPrototype {
    const char* name;
    const RuntimeClassMethodPrototype* methods;
    std::size_t method_count;
};

struct CompiledUnit final : Object {
    const char* source_name{nullptr};
    const RuntimeFunctionPrototype* function_prototypes{nullptr};
    std::size_t function_prototype_count{0};
    const RuntimeClassPrototype* class_prototypes{nullptr};
    std::size_t class_prototype_count{0};

    static std::size_t extra_size(const CompiledUnitBuilder& builder);
    void fill(const CompiledUnitBuilder& builder) noexcept;
    void trace(GarbageCollector& collector) override;
};

} // namespace alang
