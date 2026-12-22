#include "alang/compiled_unit.h"

#include "alang/gc.h"

namespace alang {

void CompiledUnit::trace(GarbageCollector& collector) {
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

} // namespace alang
