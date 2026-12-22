#pragma once

#include "alang/value.h"

#include <cstdint>
#include <cstdio>

namespace alang {

inline constexpr char IO_GLOBAL_NAME[] = "io";
inline constexpr char IO_FILE_CLASS_FIELD_NAME[] = "file";

enum class IOFileKind : std::uint8_t {
    Owned,
    StandardInput,
    StandardOutput,
    StandardError,
};

// A FILE wrapper managed by the ordinary GC object model. Files opened by
// io.open are closed by the destructor if the script did not close them.
// Standard streams are borrowed from VM and are never closed by this object.
struct IOFileObject final : ObjectInstance {
    VM* owner;
    std::FILE* file;
    IOFileKind kind;

    IOFileObject(VM* owner, ClassObject* source, std::FILE* file, IOFileKind kind)
        : ObjectInstance(source), owner(owner), file(file), kind(kind) {}

    ~IOFileObject() override;

    std::FILE* handle() const noexcept;

    bool is_owned() const noexcept { return kind == IOFileKind::Owned; }

    bool is_closed() const noexcept { return is_owned() && file == nullptr; }
};

void register_io(VM& vm);

} // namespace alang
