#pragma once

namespace alang {

struct VM;

inline constexpr char OS_GLOBAL_NAME[] = "os";

void register_os(VM& vm);

} // namespace alang
