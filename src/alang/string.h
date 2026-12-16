#pragma once

#include <string_view>

namespace alang {

struct VM;

inline constexpr std::string_view STRING_GLOBAL_NAME = "string";

// Register the non-newable `string` Class that owns instance methods and
// static helpers.
void register_string(VM& vm);

} // namespace alang
