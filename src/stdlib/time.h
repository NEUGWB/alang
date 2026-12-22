#pragma once

#include "alang/value.h"

#include <cstdint>
#include <ctime>

namespace alang {

inline constexpr char TIME_GLOBAL_NAME[] = "time";

// Immutable calendar-time value produced by time.local/time.gmt. The
// public script fields mirror calendar; timestamp retains the original
// subsecond value, and format uses calendar so neither depends on field-table
// mutations from C++.
struct TimeStructObject final : ObjectInstance {
    std::tm calendar;
    double timestamp;
    std::int64_t utc_offset;

    TimeStructObject(ClassObject* source, const std::tm& calendar, double timestamp, std::int64_t utc_offset)
        : ObjectInstance(source), calendar(calendar), timestamp(timestamp), utc_offset(utc_offset) {}
};

void register_time(VM& vm);

} // namespace alang
