#pragma once

namespace alang {

inline constexpr char MATH_GLOBAL_NAME[] = "math";

struct VM;

// Registers the optional math namespace and its VM-local random generator.
void register_math(VM& vm);

} // namespace alang
