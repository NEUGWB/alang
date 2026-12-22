#include "stdlib/range.h"

#include "alang/native.h"
#include "alang/vm.h"

#include <iterator>
#include <limits>
#include <stdexcept>

namespace alang {
namespace {

int range_next(VM& vm) {
    NativeCall call(vm, "range iterator");
    const std::int64_t current = call.capture(0).as_int();
    const std::int64_t stop = call.capture(1).as_int();
    const std::int64_t step = call.capture(2).as_int();
    if (step > 0 ? current >= stop : current <= stop) {
        return 0;
    }

    // Overflow would pass every representable stop in this direction. Mark
    // the iterator exhausted instead of overflowing or wrapping back around.
    const bool overflow = step > 0 ? current > std::numeric_limits<std::int64_t>::max() - step
                                   : current < std::numeric_limits<std::int64_t>::min() - step;
    call.set_capture(0, Value(overflow ? stop : current + step));
    return call.return_value(Value(current));
}

int builtin_range(VM& vm) {
    NativeCall call(vm, RANGE_GLOBAL_NAME);
    if (!call.expect_arguments(1, 3)) {
        return 0;
    }
    for (std::size_t index = 0; index < call.argument_count(); ++index) {
        if (!call.expect_type(index, ValueType::Int)) {
            return 0;
        }
    }

    const bool has_start = call.argument_count() != 1;
    const std::int64_t start = has_start ? call.argument(0).as_int() : 0;
    const std::int64_t stop = call.argument(has_start ? 1 : 0).as_int();
    const std::int64_t step = call.argument_count() == 3 ? call.argument(2).as_int() : 1;
    if (step == 0) {
        return call.error("step must not be zero");
    }
    return call.return_value(make_range(vm, start, stop, step));
}

} // namespace

Value make_range(VM& vm, std::int64_t start, std::int64_t stop, std::int64_t step) {
    if (step == 0) {
        throw std::invalid_argument("range step must not be zero");
    }
    const Value captures[] = {Value(start), Value(stop), Value(step)};
    return vm.make_c_function(range_next, 0, captures, std::size(captures));
}

void register_range(VM& vm) { vm.define_global(RANGE_GLOBAL_NAME, vm.make_c_function(builtin_range)); }

} // namespace alang
