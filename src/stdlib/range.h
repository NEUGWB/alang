#pragma once

#include "alang/value.h"

#include <cstdint>

namespace alang {

inline constexpr char RANGE_GLOBAL_NAME[] = "range";

void register_range(VM& vm);

// Creates a single-pass integer iterator, including start and excluding stop.
// A zero step throws std::invalid_argument. Registration is not required.
// Root the returned Value before another VM allocation.
Value make_range(VM& vm, std::int64_t start, std::int64_t stop, std::int64_t step = 1);

inline Value make_range(VM& vm, std::int64_t stop) { return make_range(vm, 0, stop); }

} // namespace alang
