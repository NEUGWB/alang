#pragma once

#include "alang/slot_buffer.h"
#include "alang/value.h"

#include <cstddef>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>

namespace alang {

struct VM;

class GarbageCollector {
public:
    class RootGuard {
    public:
        RootGuard(GarbageCollector& collector, Object* object);
        RootGuard(GarbageCollector& collector, Object* const* objects, std::size_t count);
        RootGuard(GarbageCollector& collector, const Value* values, std::size_t count);
        ~RootGuard();

        RootGuard(const RootGuard&) = delete;
        RootGuard& operator=(const RootGuard&) = delete;

    private:
        void reserve_slots();
        void append(Object* object);

        GarbageCollector& collector;
        std::size_t base;
        std::size_t count;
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
        return track(construct<T>(sizeof(T), std::forward<Args>(args)...), sizeof(T));
    }

    // Allocate an Object together with fixed-size trailing storage.
    template <typename T, typename... Args>
    typename std::enable_if<std::is_base_of<Object, T>::value, T*>::type allocate_extra(std::size_t extra_size,
        Args&&... args) {
        if (extra_size > std::numeric_limits<std::size_t>::max() - sizeof(T)) {
            throw std::bad_array_new_length();
        }

        const std::size_t allocation_size = sizeof(T) + extra_size;
        collect_if_needed(allocation_size);

        return track(construct<T>(allocation_size, std::forward<Args>(args)...), allocation_size);
    }

    RootGuard root(Object* object) { return RootGuard(*this, object); }
    RootGuard root(const Value& value) { return RootGuard(*this, value.is_gc_object() ? value.as_object() : nullptr); }
    RootGuard root(Object* const* roots, std::size_t count) { return RootGuard(*this, roots, count); }
    RootGuard root(const Value* values, std::size_t count) { return RootGuard(*this, values, count); }

    void collect();
    void mark(const Value& value);
    void mark(const StringValue& value);
    void mark(Object* object);
    void mark(const ValueFields& fields);
    // Called only while tracing a reachable FieldObject.
    void register_weak_fields(FieldObject* object);

    std::size_t allocated_bytes() const noexcept { return allocated_byte_count; }
    std::size_t object_count() const noexcept { return objects.size() + linked_count; }
    std::size_t next_collection() const noexcept { return collection_threshold; }
    void set_next_collection(std::size_t bytes) noexcept { collection_threshold = bytes; }
    bool owns(const Object* object) const noexcept;

    // Linked objects may be released when their owner no longer references them.
    // An explicit temporary root defers release to GC.
    void release_linked(GCLinkedObject* object) noexcept;

private:
    friend class RootGuard;

    static constexpr std::size_t INITIAL_THRESHOLD = 1024 * 1024;

    void collect_if_needed(std::size_t allocation_size);
    static void destroy(Object* object) noexcept;
    void link_object(GCLinkedObject* object) noexcept;
    void unlink_object(GCLinkedObject* object) noexcept;

    template <typename T, typename... Args> static T* construct(std::size_t allocation_size, Args&&... args) {
        static_assert(alignof(T) <= alignof(std::max_align_t), "GC allocation requires fundamental alignment");
        void* storage = ::operator new(allocation_size);
        try {
            return ::new (storage) T(std::forward<Args>(args)...);
        } catch (...) {
            ::operator delete(storage);
            throw;
        }
    }

    template <typename T> T* track(T* object, std::size_t allocation_size) {
        object->gc_size = allocation_size;
        object->bind_gc(*this);
        if constexpr (std::is_base_of<GCLinkedObject, T>::value) {
            link_object(object);
        } else {
            try {
                objects.push_back(object);
            } catch (...) {
                destroy(object);
                throw;
            }
        }
        allocated_byte_count += allocation_size;
        return object;
    }

    void trace_roots();
    void trace_references();
    void process_weak_fields();
    void sweep();
    VM& vm;
    SlotBuffer<Object*, 64> objects;
    GCLinkedObject* first_linked{nullptr};
    std::size_t linked_count{0};
    SlotBuffer<Object*, 64> gray;
    SlotBuffer<FieldObject*, 16> weak_fields;
    SlotBuffer<Object*, 16> temporary_roots;
    std::size_t allocated_byte_count{0};
    std::size_t collection_threshold{INITIAL_THRESHOLD};
    bool is_collecting{false};
};

} // namespace alang
