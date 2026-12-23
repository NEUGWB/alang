#pragma once

#include <string_view>

namespace alang {

struct VM;

inline constexpr const char* LOADFILE_GLOBAL_NAME = "loadfile";
inline constexpr const char* IMPORT_GLOBAL_NAME = "import";

void register_loaders(VM& vm);

namespace aux {

bool dostring(VM& vm, std::string_view source);

bool dofile(VM& vm, std::string_view filename);

} // namespace aux

} // namespace alang
