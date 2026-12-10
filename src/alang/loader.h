#pragma once

namespace alang {

struct VM;

inline constexpr const char* DOSTRING_GLOBAL_NAME = "dostring";
inline constexpr const char* DOFILE_GLOBAL_NAME = "dofile";

void register_loaders(VM& vm);

} // namespace alang
