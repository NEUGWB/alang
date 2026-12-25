#pragma once

#include "alang/slot_buffer_object.h"

#include <cstdint>
#include <string>

namespace alang {

inline constexpr char ERROR_GLOBAL_NAME[] = "error";
inline constexpr char ERROR_MESSAGE_FIELD_NAME[] = "message";

enum class ErrorFrameKind : std::uint8_t {
    Chunk,
    Function,
    CFunction,
};

// A stable snapshot of one call frame. It deliberately does not retain
// FrameInfo: execution frames are discarded while an Error may outlive them.
struct ErrorFrame {
    ErrorFrameKind kind{ErrorFrameKind::Chunk};
    StringValue source;
    StringValue function;
    std::uint32_t line{0};
    std::uint32_t function_index{0};
    std::uintptr_t c_function{0};
};

template <> struct SlotBufferTrace<ErrorFrame> {
    static constexpr bool supported = true;

    static void mark(GarbageCollector& collector, const ErrorFrame& frame) {
        collector.mark(frame.source);
        collector.mark(frame.function);
    }
};

struct ErrorObject final : ObjectInstance {
    StringValue original_message;
    SlotBufferObject<ErrorFrame>* frames{nullptr};

    ErrorObject(ClassObject* class_value, StringValue message)
        : ObjectInstance(class_value), original_message(message) {}

    void trace(GarbageCollector& collector) override;

    std::string_view message() const noexcept;

    std::size_t frame_count() const noexcept { return frames == nullptr ? 0 : frames->size; }

    void append_frame(const ErrorFrame& frame) {
        assert(frames != nullptr);
        frames->push_back(frame);
    }

    // Includes the source location, message, and formatted stack traceback.
    // The structured frames remain available to hosts through `frames`.
    std::string trace_text() const;
};

// Thread keeps the current Error as a GC object. This small wrapper preserves
// the convenient empty()/as_value() interface used by embedders.
class ThreadError {
public:
    bool empty() const noexcept { return object == nullptr; }
    ErrorObject* get() const noexcept { return object; }
    Value as_value() const noexcept { return object == nullptr ? Value::null() : Value::from_instance(object); }
    std::string_view message() const noexcept { return object == nullptr ? std::string_view{} : object->message(); }
    std::string trace_text() const { return object == nullptr ? std::string{} : object->trace_text(); }
    void set(ErrorObject* value) noexcept { object = value; }
    void clear() noexcept { object = nullptr; }

private:
    ErrorObject* object{nullptr};
};

struct VM;

void register_error(VM& vm);

} // namespace alang
