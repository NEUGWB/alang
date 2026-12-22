#pragma once

#include "alang/bytecode.h"
#include "alang/value.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace alang {

struct UpvalueDescriptor {
    bool from_local; // true: 父函数 local；false: 父函数 upvalue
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
    // Hand-written bytecode keeps the full register window by default.
    // Compiler-produced prototypes overwrite this with their measured peak.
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

struct CompiledUnit final : Object {
    StringValue source_name;

    // Appending nested prototypes must not move prototype 0: VM's handwritten
    // bytecode compatibility fields reference its code and lookup tables.
    std::deque<FunctionPrototype> function_prototypes;
    std::vector<ClassPrototype> class_prototypes;

    // Prototype 0 is the root chunk function. Nested functions use later slots.
    CompiledUnit() : function_prototypes(1) {}

    void trace(GarbageCollector& collector) override;
};

} // namespace alang
