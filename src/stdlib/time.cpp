#include "stdlib/time.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace alang {

namespace {

void time_runtime_error(VM& vm, const char* function, std::string_view message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": time." + function + ": " + std::string(message));
}

bool expect_arguments(VM& vm, const char* function, std::size_t expected) {
    if (vm.current_thread()->argument_count() == expected) {
        return true;
    }
    time_runtime_error(vm, function,
        "expects " + std::to_string(expected) + (expected == 1 ? " argument" : " arguments"));
    return false;
}

void add_time_function(VM& vm, ClassObject& time, const char* name, CFunction function, std::size_t arity) {
    Value callable = vm.make_c_function(function, arity);
    auto callable_root = vm.gc.root(callable);
    time.set_field(vm.make_string_value(name), callable);
}

ClassObject* time_class(VM& vm) {
    const Value* value = vm.find_global(TIME_GLOBAL_NAME);
    return value != nullptr && value->is_class() ? value->as_class() : nullptr;
}

double current_unix_seconds() {
    const auto elapsed = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration<double>(elapsed).count();
}

int builtin_time_now(VM& vm) {
    if (!expect_arguments(vm, "now", 0)) {
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(current_unix_seconds()));
    return 1;
}

bool timestamp_argument(VM& vm, const char* function, double& timestamp, std::time_t& whole_seconds_result) {
    long double whole_seconds = 0.0L;
    const std::size_t argument_count = vm.current_thread()->argument_count();
    if (argument_count == 0) {
        timestamp = current_unix_seconds();
        whole_seconds = std::floor(static_cast<long double>(timestamp));
    } else if (argument_count == 1) {
        const Value& value = vm.current_thread()->stack.local(0);
        if (value.is_int()) {
            const std::int64_t integer_timestamp = value.as_int();
            timestamp = static_cast<double>(integer_timestamp);
            whole_seconds = static_cast<long double>(integer_timestamp);
        } else if (value.is_float()) {
            timestamp = value.as_float();
            if (!std::isfinite(timestamp)) {
                time_runtime_error(vm, function, "timestamp must be finite");
                return false;
            }
            whole_seconds = std::floor(static_cast<long double>(timestamp));
        } else {
            time_runtime_error(vm, function, "timestamp must be int or float");
            return false;
        }
    } else {
        time_runtime_error(vm, function, "expects zero or 1 argument");
        return false;
    }

    const long double minimum = static_cast<long double>(std::numeric_limits<std::time_t>::lowest());
    const long double maximum = static_cast<long double>(std::numeric_limits<std::time_t>::max());
    if (whole_seconds < minimum || whole_seconds > maximum) {
        time_runtime_error(vm, function, "timestamp is out of range");
        return false;
    }
    whole_seconds_result = static_cast<std::time_t>(whole_seconds);
    return true;
}

bool convert_calendar(std::time_t timestamp, bool gmt, std::tm& result) {
#if defined(_WIN32)
    return gmt ? ::gmtime_s(&result, &timestamp) == 0 : ::localtime_s(&result, &timestamp) == 0;
#else
    return gmt ? ::gmtime_r(&timestamp, &result) != nullptr : ::localtime_r(&timestamp, &result) != nullptr;
#endif
}

void set_int_field(VM& vm, FieldObject& object, const char* name, int value) {
    object.set_field(vm.make_string_value(name), Value(static_cast<std::int64_t>(value)));
}

std::int64_t calendar_seconds(const std::tm& value) noexcept;

Value make_time_struct(VM& vm, const std::tm& calendar, double timestamp, std::int64_t utc_offset) {
    ClassObject* type = time_class(vm);
    if (type == nullptr) {
        return Value::null();
    }

    Value result = Value::from_instance(vm.allocate<TimeStructObject>(type, calendar, timestamp, utc_offset));
    auto result_root = vm.gc.root(result);
    TimeStructObject& object = *static_cast<TimeStructObject*>(result.as_instance());
    set_int_field(vm, object, "year", calendar.tm_year + 1900);
    set_int_field(vm, object, "month", calendar.tm_mon + 1);
    set_int_field(vm, object, "day", calendar.tm_mday);
    set_int_field(vm, object, "hour", calendar.tm_hour);
    set_int_field(vm, object, "minute", calendar.tm_min);
    set_int_field(vm, object, "second", calendar.tm_sec);
    set_int_field(vm, object, "weekday", calendar.tm_wday);
    set_int_field(vm, object, "yearday", calendar.tm_yday);
    object.set_field(vm.make_string_value("is_dst"), Value(calendar.tm_isdst > 0));
    object.set_field(vm.make_string_value("utc_offset"), Value(utc_offset));
    object.frozen = true;
    return result;
}

template <bool Gmt> int builtin_time_convert(VM& vm) {
    const char* function = Gmt ? "gmt" : "local";
    double timestamp = 0.0;
    std::time_t whole_seconds{};
    if (!timestamp_argument(vm, function, timestamp, whole_seconds)) {
        return 0;
    }
    std::tm calendar{};
    if (!convert_calendar(whole_seconds, Gmt, calendar)) {
        time_runtime_error(vm, function, "timestamp cannot be converted to calendar time");
        return 0;
    }

    std::int64_t utc_offset = 0;
    if constexpr (!Gmt) {
        std::tm gmt_calendar{};
        if (!convert_calendar(whole_seconds, true, gmt_calendar)) {
            time_runtime_error(vm, function, "timestamp cannot be converted to GMT");
            return 0;
        }
        utc_offset = calendar_seconds(calendar) - calendar_seconds(gmt_calendar);
    }

    Value result = make_time_struct(vm, calendar, timestamp, utc_offset);
    if (result.is_null()) {
        time_runtime_error(vm, function, "time class is not registered");
        return 0;
    }
    vm.current_thread()->stack.set_local(0, result);
    return 1;
}

TimeStructObject* time_struct_argument(VM& vm, const char* function, int index) {
    const Value& value = vm.current_thread()->stack.local(index);
    if (!value.is_instance()) {
        time_runtime_error(vm, function, "argument " + std::to_string(index + 1) + " must be time");
        return nullptr;
    }
    TimeStructObject* result = dynamic_cast<TimeStructObject*>(value.as_instance());
    if (result == nullptr) {
        time_runtime_error(vm, function, "argument " + std::to_string(index + 1) + " must be time");
    }
    return result;
}

bool format_argument(VM& vm, const char* function, std::string& result) {
    const Value& value = vm.current_thread()->stack.local(1);
    if (!value.is_string()) {
        time_runtime_error(vm, function, "argument 2 must be string");
        return false;
    }
    const std::string_view format = value.as_string_view();
    if (format.find('\0') != std::string_view::npos) {
        time_runtime_error(vm, function, "format contains a null byte");
        return false;
    }
    result.assign(format.data(), format.size());
    return true;
}

int builtin_time_format(VM& vm) {
    if (!expect_arguments(vm, "format", 2)) {
        return 0;
    }
    TimeStructObject* value = time_struct_argument(vm, "format", 0);
    std::string format;
    if (value == nullptr || !format_argument(vm, "format", format)) {
        return 0;
    }
    if (format.empty()) {
        vm.current_thread()->stack.set_local(0, vm.make_string({}));
        return 1;
    }

    constexpr std::size_t MAX_FORMATTED_SIZE = 1024 * 1024;
    std::vector<char> buffer(128);
    while (buffer.size() <= MAX_FORMATTED_SIZE) {
        const std::size_t length = std::strftime(buffer.data(), buffer.size(), format.c_str(), &value->calendar);
        if (length != 0) {
            vm.current_thread()->stack.set_local(0, vm.make_string(std::string_view(buffer.data(), length)));
            return 1;
        }
        buffer.resize(buffer.size() * 2);
    }
    time_runtime_error(vm, "format", "formatted result is too large or the format is invalid");
    return 0;
}

std::int64_t days_from_civil(int year, unsigned month, unsigned day) noexcept {
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = static_cast<unsigned>(year - era * 400);
    const unsigned adjusted_month = month > 2 ? month - 3 : month + 9;
    const unsigned day_of_year = (153 * adjusted_month + 2) / 5 + day - 1;
    const unsigned day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(day_of_era);
}

std::int64_t calendar_seconds(const std::tm& value) noexcept {
    const std::int64_t days =
        days_from_civil(value.tm_year + 1900, static_cast<unsigned>(value.tm_mon + 1), value.tm_mday);
    return days * 86400 + static_cast<std::int64_t>(value.tm_hour) * 3600 +
           static_cast<std::int64_t>(value.tm_min) * 60 + static_cast<std::int64_t>(value.tm_sec);
}

} // namespace

void register_time(VM& vm) {
    const StringValue time_name = vm.make_string_value(TIME_GLOBAL_NAME);
    auto time_name_root = vm.gc.root(time_name.as_value());
    Value time_type = Value::from_class(vm.make_class(time_name, false));
    auto time_type_root = vm.gc.root(time_type);
    ClassObject& time = *time_type.as_class();

    add_time_function(vm, time, "now", builtin_time_now, 0);
    add_time_function(vm, time, "local", builtin_time_convert<false>, 1);
    add_time_function(vm, time, "gmt", builtin_time_convert<true>, 1);
    add_time_function(vm, time, "format", builtin_time_format, 2);
    time.frozen = true;
    vm.define_global(TIME_GLOBAL_NAME, time_type);
}

} // namespace alang
