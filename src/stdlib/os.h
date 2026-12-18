#pragma once

#include "alang/vm.h"

namespace alang {

inline constexpr char OS_GLOBAL_NAME[] = "os";

void register_os(VM& vm);

} // namespace alang
