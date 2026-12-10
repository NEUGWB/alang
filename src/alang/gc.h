#pragma once

#include "alang/value.h"

#include <cstddef>
#include <type_traits>
#include <utility>
#include <vector>

namespace alang {

struct VM;

class GarbageCollector {
public:
    class RootGuard {
    public:
        RootGuard(GarbageCollector& collector, Object* object);
        ~RootGuard();

        RootGuard(const RootGuard&) = delete;
        RootGuard& operator=(const RootGuard&) = delete;

    private:
        GarbageCollector& collector;
        Object* object;
    };

    explicit GarbageCollector(VM& vm) noexcept : vm(vm) {}
    ~GarbageCollector();

    GarbageCollector(const GarbageCollector&) = delete;
    GarbageCollector& operator=(const GarbageCollector&) = delete;

    // C++17 constraint. With C++20 this can be expressed as
    // template<std::derived_from<Object> T, typename... Args>.
    template <typename T, typename... Args>
    typename std::enable_if<std::is_base_of<Object, T>::value, T*>::type allocate(Args&&... args) {
        collect_if_needed(sizeof(T));

        T* object = new T(std::forward<Args>(args)...);
        object->gc_size = sizeof(T);
        try {
            objects.push_back(object);
        } catch (...) {
            delete object;
            throw;
        }
        allocated_byte_count += sizeof(T);
        return object;
    }

    RootGuard root(Object* object) { return RootGuard(*this, object); }
    RootGuard root(const Value& value) { return RootGuard(*this, value.is_object() ? value.as_object() : nullptr); }

    void collect();
    void mark(const Value& value);
    void mark(Object* object);
    void mark(const ValueFields& fields);

    std::size_t allocated_bytes() const noexcept { return allocated_byte_count; }
    std::size_t object_count() const noexcept { return objects.size(); }
    std::size_t next_collection() const noexcept { return collection_threshold; }
    void set_next_collection(std::size_t bytes) noexcept { collection_threshold = bytes; }

private:
    friend class RootGuard;

    static constexpr std::size_t INITIAL_THRESHOLD = 1024 * 1024;

    void collect_if_needed(std::size_t allocation_size);
    void push_temporary_root(Object* object);
    void pop_temporary_root(Object* object) noexcept;
    void trace_roots();
    void trace_references();
    void sweep();

    VM& vm;
    std::vector<Object*> objects;
    std::vector<Object*> gray;
    std::vector<Object*> temporary_roots;
    std::size_t allocated_byte_count{0};
    std::size_t collection_threshold{INITIAL_THRESHOLD};
    bool is_collecting{false};
};

} // namespace alang
