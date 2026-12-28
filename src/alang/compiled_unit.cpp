#include "alang/compiled_unit.h"

#include "alang/gc.h"

#include <cassert>
#include <cstring>
#include <limits>
#include <new>

namespace alang {

void CompiledUnitBuilder::trace(GarbageCollector& collector) const {
    collector.mark(source_name);
    for (const FunctionPrototype& prototype : function_prototypes) {
        collector.mark(prototype.name);
        for (const LocalDebugInfo& local : prototype.locals) {
            collector.mark(local.name);
        }
        for (const UpvalueDescriptor& upvalue : prototype.upvalues) {
            collector.mark(upvalue.name);
        }
        for (const Value& constant : prototype.constants) {
            collector.mark(constant);
        }
    }
    for (const ClassPrototype& prototype : class_prototypes) {
        collector.mark(prototype.name);
        for (const ClassMethodPrototype& method : prototype.methods) {
            collector.mark(method.name);
        }
    }
}

namespace {

struct Layout {
    unsigned char* storage;
    std::size_t offset{sizeof(CompiledUnit)};

    template <typename T> static void begin_lifetime(T* target) noexcept {
        ::new (static_cast<void*>(target)) T;
    }

    static void begin_lifetime(Value* target) noexcept {
        ::new (static_cast<void*>(target)) Value(Value::null());
    }

    void* reserve_bytes(std::size_t byte_count, std::size_t alignment) {
        if (byte_count == 0) {
            return nullptr;
        }
        if (offset > std::numeric_limits<std::size_t>::max() - (alignment - 1)) {
            throw std::bad_array_new_length();
        }
        const std::size_t aligned = (offset + alignment - 1) & ~(alignment - 1);
        if (byte_count > std::numeric_limits<std::size_t>::max() - aligned) {
            throw std::bad_array_new_length();
        }
        offset = aligned + byte_count;
        return storage == nullptr ? nullptr : storage + aligned;
    }

    template <typename T> T* reserve(std::size_t count) {
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::bad_array_new_length();
        }
        T* result = static_cast<T*>(reserve_bytes(count * sizeof(T), alignof(T)));
        if (result != nullptr) {
            // C++17 requires each object lifetime to begin before assignment into raw storage.
            for (std::size_t i = 0; i < count; ++i) {
                begin_lifetime(result + i);
            }
        }
        return result;
    }

    const RuntimeStringLiteral* literal(std::string_view text) {
        auto* result = static_cast<RuntimeStringLiteral*>(
            reserve_bytes(sizeof(RuntimeStringLiteral) + text.size(), alignof(RuntimeStringLiteral)));
        if (result != nullptr) {
            begin_lifetime(result);
            result->length = text.size();
            std::memcpy(result->data, text.data(), text.size());
            result->data[text.size()] = '\0';
        }
        return result;
    }

    const char* string(const StringValue& value) {
        const std::string_view text = value.view();
        char* result = reserve<char>(text.size() + 1);
        if (result != nullptr) {
            if (!text.empty()) {
                std::memcpy(result, text.data(), text.size());
            }
            result[text.size()] = '\0';
        }
        return result;
    }
};

void arrange(const CompiledUnitBuilder& builder, CompiledUnit* unit, Layout& layout) {
    const char* source_name = layout.string(builder.source_name);
    RuntimeFunctionPrototype* functions = layout.reserve<RuntimeFunctionPrototype>(builder.function_prototypes.size());
    RuntimeClassPrototype* classes = layout.reserve<RuntimeClassPrototype>(builder.class_prototypes.size());
    if (unit != nullptr) {
        unit->source_name = source_name;
        unit->function_prototypes = functions;
        unit->function_prototype_count = builder.function_prototypes.size();
        unit->class_prototypes = classes;
        unit->class_prototype_count = builder.class_prototypes.size();
    }
    for (std::size_t i = 0; i < builder.function_prototypes.size(); ++i) {
        const FunctionPrototype& source = builder.function_prototypes[i];
        const char* name = layout.string(source.name);
        RuntimeUpvalueDescriptor* upvalues = layout.reserve<RuntimeUpvalueDescriptor>(source.upvalues.size());
        Instruction* code = layout.reserve<Instruction>(source.code.size());
        std::uint32_t* lines = layout.reserve<std::uint32_t>(source.lines.size());
        RuntimeLocalDebugInfo* locals = layout.reserve<RuntimeLocalDebugInfo>(source.locals.size());
        Value* constants = layout.reserve<Value>(source.constants.size());
        auto* constant_strings = layout.reserve<const RuntimeStringLiteral*>(source.constants.size());
        std::size_t* constant_hashes = layout.reserve<std::size_t>(source.constants.size());
        Object** promoted_strings = layout.reserve<Object*>(source.constants.size());
        if (unit != nullptr) {
            functions[i] = RuntimeFunctionPrototype{name, source.entry, source.arity, source.stack_size,
                source.variadic, upvalues, source.upvalues.size(), code, source.code.size(), lines, source.lines.size(),
                locals, source.locals.size(), constants, source.constants.size(), constant_strings, constant_hashes,
                promoted_strings};
            for (std::size_t j = 0; j < source.code.size(); ++j) {
                code[j] = source.code[j];
            }
            for (std::size_t j = 0; j < source.lines.size(); ++j) {
                lines[j] = source.lines[j];
            }
            for (std::size_t j = 0; j < source.constants.size(); ++j) {
                const Value& item = source.constants[j];
                constants[j] = item.is_string() && !item.is_short_string() ? Value::null() : item;
                constant_hashes[j] = 0;
                promoted_strings[j] = nullptr;
            }
            // Mark only constant names used by lookup instructions, then hash each once.
            for (Instruction instruction : source.code) {
                std::size_t index;
                switch (GET_OP(instruction)) {
                    case Op::GetMemberConst:
                    case Op::GetGlobalConst: index = static_cast<std::size_t>(GET_Bx(instruction)); break;
                    case Op::CallMemberResults: index = static_cast<std::size_t>(GET_Bx(instruction)); break;
                    case Op::CallMember:
                    case Op::CallMemberVararg:
                        if (!GET_K(instruction))
                            continue;
                        index = static_cast<std::size_t>(GET_B(instruction));
                        break;
                    default: continue;
                }
                constant_hashes[index] = 1;
            }
            for (std::size_t j = 0; j < source.constants.size(); ++j) {
                if (constant_hashes[j] != 0) {
                    constant_hashes[j] = ValueHash{}(source.constants[j]);
                }
            }
        }
        for (std::size_t j = 0; j < source.constants.size(); ++j) {
            const Value& item = source.constants[j];
            const RuntimeStringLiteral* text =
                item.is_string() && !item.is_short_string() ? layout.literal(item.as_string_view()) : nullptr;
            if (unit != nullptr) {
                constant_strings[j] = text;
            }
        }
        for (std::size_t j = 0; j < source.upvalues.size(); ++j) {
            const UpvalueDescriptor& item = source.upvalues[j];
            const char* item_name = layout.string(item.name);
            if (unit != nullptr) {
                upvalues[j] = RuntimeUpvalueDescriptor{item.from_local, item.index, item_name};
            }
        }
        for (std::size_t j = 0; j < source.locals.size(); ++j) {
            const LocalDebugInfo& item = source.locals[j];
            const char* item_name = layout.string(item.name);
            if (unit != nullptr) {
                locals[j] = RuntimeLocalDebugInfo{item_name, item.slot, item.start_pc, item.end_pc, item.scope_depth};
            }
        }
    }
    for (std::size_t i = 0; i < builder.class_prototypes.size(); ++i) {
        const ClassPrototype& source = builder.class_prototypes[i];
        const char* name = layout.string(source.name);
        RuntimeClassMethodPrototype* methods = layout.reserve<RuntimeClassMethodPrototype>(source.methods.size());
        if (unit != nullptr) {
            classes[i] = RuntimeClassPrototype{name, methods, source.methods.size()};
        }
        for (std::size_t j = 0; j < source.methods.size(); ++j) {
            const ClassMethodPrototype& item = source.methods[j];
            const char* item_name = layout.string(item.name);
            if (unit != nullptr) {
                methods[j] = RuntimeClassMethodPrototype{item_name, item.function_prototype};
            }
        }
    }
}

} // namespace

std::size_t CompiledUnit::extra_size(const CompiledUnitBuilder& builder) {
    Layout layout{nullptr};
    arrange(builder, nullptr, layout);
    return layout.offset - sizeof(CompiledUnit);
}

void CompiledUnit::fill(const CompiledUnitBuilder& builder) noexcept {
    Layout layout{reinterpret_cast<unsigned char*>(this)};
    arrange(builder, this, layout);
    assert(layout.offset == gc_size);
}

void CompiledUnit::trace(GarbageCollector& collector) {
    for (std::size_t i = 0; i < function_prototype_count; ++i) {
        const RuntimeFunctionPrototype& prototype = function_prototypes[i];
        for (std::size_t j = 0; j < prototype.constant_count; ++j) {
            collector.mark(prototype.constants[j]);
            collector.mark(prototype.promoted_strings[j]);
        }
    }
}

} // namespace alang
