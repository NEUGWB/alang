#include "stdlib/math.h"

#include "alang/vm.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>

namespace alang {

namespace {

struct RandomStateObject final : ObjectInstance {
    std::mt19937_64 generator;

    explicit RandomStateObject(ClassObject* source) : ObjectInstance(source) { seed_from_entropy(); }

    void seed_from_entropy() {
        std::random_device device;
        std::array<std::uint32_t, 8> values{};
        for (std::uint32_t& value : values) {
            value = device();
        }
        std::seed_seq sequence(values.begin(), values.end());
        generator.seed(sequence);
    }
};

void math_runtime_error(VM& vm, const char* function, const std::string& message) {
    Thread& thread = *vm.current_thread();
    thread.set_error("ip=" + std::to_string(thread.ip) + ": math." + function + ": " + message);
}

bool expect_arguments(VM& vm, const char* function, std::size_t expected) {
    const std::size_t actual = vm.current_thread()->argument_count();
    if (actual == expected) {
        return true;
    }
    math_runtime_error(vm, function,
        "expects " + std::to_string(expected) + (expected == 1 ? " argument" : " arguments"));
    return false;
}

bool number_argument(VM& vm, const char* function, int index, double& result) {
    const Value& value = vm.current_thread()->stack.local(index);
    if (value.is_int()) {
        result = static_cast<double>(value.as_int());
        return true;
    }
    if (value.is_float()) {
        result = value.as_float();
        return true;
    }
    math_runtime_error(vm, function, "argument " + std::to_string(index + 1) + " must be int or float");
    return false;
}

bool int_argument(VM& vm, const char* function, int index, std::int64_t& result) {
    const Value& value = vm.current_thread()->stack.local(index);
    if (value.is_int()) {
        result = value.as_int();
        return true;
    }
    math_runtime_error(vm, function, "argument " + std::to_string(index + 1) + " must be int");
    return false;
}

bool exponent_argument(VM& vm, const char* function, int index, int& result) {
    std::int64_t value = 0;
    if (!int_argument(vm, function, index, value)) {
        return false;
    }
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
        math_runtime_error(vm, function, "exponent is out of range");
        return false;
    }
    result = static_cast<int>(value);
    return true;
}

#define ALANG_MATH_UNARY_FUNCTIONS(X)                                                                                  \
    X(acos, std::acos)                                                                                                 \
    X(asin, std::asin)                                                                                                 \
    X(atan, std::atan)                                                                                                 \
    X(acosh, std::acosh)                                                                                               \
    X(asinh, std::asinh)                                                                                               \
    X(atanh, std::atanh)                                                                                               \
    X(cos, std::cos)                                                                                                   \
    X(sin, std::sin)                                                                                                   \
    X(tan, std::tan)                                                                                                   \
    X(cosh, std::cosh)                                                                                                 \
    X(sinh, std::sinh)                                                                                                 \
    X(tanh, std::tanh)                                                                                                 \
    X(exp, std::exp)                                                                                                   \
    X(exp2, std::exp2)                                                                                                 \
    X(expm1, std::expm1)                                                                                               \
    X(log, std::log)                                                                                                   \
    X(log10, std::log10)                                                                                               \
    X(log2, std::log2)                                                                                                 \
    X(log1p, std::log1p)                                                                                               \
    X(sqrt, std::sqrt)                                                                                                 \
    X(cbrt, std::cbrt)                                                                                                 \
    X(ceil, std::ceil)                                                                                                 \
    X(floor, std::floor)                                                                                               \
    X(trunc, std::trunc)                                                                                               \
    X(round, std::round)                                                                                               \
    X(nearbyint, std::nearbyint)                                                                                       \
    X(rint, std::rint)                                                                                                 \
    X(erf, std::erf)                                                                                                   \
    X(erfc, std::erfc)                                                                                                 \
    X(tgamma, std::tgamma)                                                                                             \
    X(lgamma, std::lgamma)                                                                                             \
    X(logb, std::logb)                                                                                                 \
    X(fabs, std::fabs)

#define DEFINE_UNARY_FUNCTION(name, function)                                                                          \
    int builtin_math_##name(VM& vm) {                                                                                  \
        if (!expect_arguments(vm, #name, 1)) {                                                                         \
            return 0;                                                                                                  \
        }                                                                                                              \
        double argument = 0.0;                                                                                         \
        if (!number_argument(vm, #name, 0, argument)) {                                                                \
            return 0;                                                                                                  \
        }                                                                                                              \
        vm.current_thread()->stack.set_local(0, Value(static_cast<double>(function(argument))));                       \
        return 1;                                                                                                      \
    }

ALANG_MATH_UNARY_FUNCTIONS(DEFINE_UNARY_FUNCTION)

#undef DEFINE_UNARY_FUNCTION

#define ALANG_MATH_BINARY_FUNCTIONS(X)                                                                                 \
    X(atan2, std::atan2)                                                                                               \
    X(pow, std::pow)                                                                                                   \
    X(hypot, std::hypot)                                                                                               \
    X(fmod, std::fmod)                                                                                                 \
    X(remainder, std::remainder)                                                                                       \
    X(copysign, std::copysign)                                                                                         \
    X(nextafter, std::nextafter)                                                                                       \
    X(fdim, std::fdim)                                                                                                 \
    X(fmin, std::fmin)                                                                                                 \
    X(fmax, std::fmax)

#define DEFINE_BINARY_FUNCTION(name, function)                                                                         \
    int builtin_math_##name(VM& vm) {                                                                                  \
        if (!expect_arguments(vm, #name, 2)) {                                                                         \
            return 0;                                                                                                  \
        }                                                                                                              \
        double left = 0.0;                                                                                             \
        double right = 0.0;                                                                                            \
        if (!number_argument(vm, #name, 0, left) || !number_argument(vm, #name, 1, right)) {                           \
            return 0;                                                                                                  \
        }                                                                                                              \
        vm.current_thread()->stack.set_local(0, Value(static_cast<double>(function(left, right))));                    \
        return 1;                                                                                                      \
    }

ALANG_MATH_BINARY_FUNCTIONS(DEFINE_BINARY_FUNCTION)

#undef DEFINE_BINARY_FUNCTION

#define ALANG_MATH_CLASSIFICATION_FUNCTIONS(X)                                                                         \
    X(isfinite, std::isfinite)                                                                                         \
    X(isinf, std::isinf)                                                                                               \
    X(isnan, std::isnan)                                                                                               \
    X(isnormal, std::isnormal)                                                                                         \
    X(signbit, std::signbit)

#define DEFINE_CLASSIFICATION_FUNCTION(name, function)                                                                 \
    int builtin_math_##name(VM& vm) {                                                                                  \
        if (!expect_arguments(vm, #name, 1)) {                                                                         \
            return 0;                                                                                                  \
        }                                                                                                              \
        double argument = 0.0;                                                                                         \
        if (!number_argument(vm, #name, 0, argument)) {                                                                \
            return 0;                                                                                                  \
        }                                                                                                              \
        vm.current_thread()->stack.set_local(0, Value(function(argument) != 0));                                       \
        return 1;                                                                                                      \
    }

ALANG_MATH_CLASSIFICATION_FUNCTIONS(DEFINE_CLASSIFICATION_FUNCTION)

#undef DEFINE_CLASSIFICATION_FUNCTION

int builtin_math_abs(VM& vm) {
    if (!expect_arguments(vm, "abs", 1)) {
        return 0;
    }
    Thread& thread = *vm.current_thread();
    const Value value = thread.stack.local(0);
    if (value.is_int()) {
        const std::int64_t integer = value.as_int();
        const std::int64_t result = integer == std::numeric_limits<std::int64_t>::min()
                                        ? std::numeric_limits<std::int64_t>::min()
                                        : (integer < 0 ? -integer : integer);
        thread.stack.set_local(0, Value(result));
        return 1;
    }
    if (value.is_float()) {
        thread.stack.set_local(0, Value(std::fabs(value.as_float())));
        return 1;
    }
    math_runtime_error(vm, "abs", "argument 1 must be int or float");
    return 0;
}

int builtin_math_fma(VM& vm) {
    if (!expect_arguments(vm, "fma", 3)) {
        return 0;
    }
    double left = 0.0;
    double right = 0.0;
    double addend = 0.0;
    if (!number_argument(vm, "fma", 0, left) || !number_argument(vm, "fma", 1, right) ||
        !number_argument(vm, "fma", 2, addend)) {
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(std::fma(left, right, addend)));
    return 1;
}

int builtin_math_clamp(VM& vm) {
    if (!expect_arguments(vm, "clamp", 3)) {
        return 0;
    }
    double value = 0.0;
    double lower = 0.0;
    double upper = 0.0;
    if (!number_argument(vm, "clamp", 0, value) || !number_argument(vm, "clamp", 1, lower) ||
        !number_argument(vm, "clamp", 2, upper)) {
        return 0;
    }
    if (lower > upper) {
        math_runtime_error(vm, "clamp", "lower bound must not exceed upper bound");
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(std::fmin(std::fmax(value, lower), upper)));
    return 1;
}

int builtin_math_frexp(VM& vm) {
    if (!expect_arguments(vm, "frexp", 1)) {
        return 0;
    }
    double value = 0.0;
    if (!number_argument(vm, "frexp", 0, value)) {
        return 0;
    }
    int exponent = 0;
    const double fraction = std::frexp(value, &exponent);
    Thread& thread = *vm.current_thread();
    thread.stack.set_local(0, Value(fraction));
    thread.stack.set_local(1, Value(static_cast<std::int64_t>(exponent)));
    return 2;
}

int builtin_math_modf(VM& vm) {
    if (!expect_arguments(vm, "modf", 1)) {
        return 0;
    }
    double value = 0.0;
    if (!number_argument(vm, "modf", 0, value)) {
        return 0;
    }
    double integer = 0.0;
    const double fraction = std::modf(value, &integer);
    Thread& thread = *vm.current_thread();
    thread.stack.set_local(0, Value(fraction));
    thread.stack.set_local(1, Value(integer));
    return 2;
}

template <bool ScaleBinary> int builtin_math_scale(VM& vm) {
    const char* name = ScaleBinary ? "scalbn" : "ldexp";
    if (!expect_arguments(vm, name, 2)) {
        return 0;
    }
    double value = 0.0;
    int exponent = 0;
    if (!number_argument(vm, name, 0, value) || !exponent_argument(vm, name, 1, exponent)) {
        return 0;
    }
    const double result = ScaleBinary ? std::scalbn(value, exponent) : std::ldexp(value, exponent);
    vm.current_thread()->stack.set_local(0, Value(result));
    return 1;
}

int builtin_math_ilogb(VM& vm) {
    if (!expect_arguments(vm, "ilogb", 1)) {
        return 0;
    }
    double value = 0.0;
    if (!number_argument(vm, "ilogb", 0, value)) {
        return 0;
    }
    vm.current_thread()->stack.set_local(0, Value(static_cast<std::int64_t>(std::ilogb(value))));
    return 1;
}

RandomStateObject& random_state(VM& vm) {
    ClosureObject* closure = vm.current_thread()->current_closure();
    assert(closure != nullptr && closure->upvalue_count == 1);
    const Value& captured = vm.read_upvalue(*closure->upvalues[0]);
    assert(captured.is_instance());
    RandomStateObject* state = dynamic_cast<RandomStateObject*>(captured.as_instance());
    assert(state != nullptr);
    return *state;
}

int builtin_math_seed(VM& vm) {
    Thread& thread = *vm.current_thread();
    const std::size_t count = thread.argument_count();
    if (count == 0) {
        random_state(vm).seed_from_entropy();
        return 0;
    }
    if (count != 1) {
        math_runtime_error(vm, "seed", "expects zero or 1 argument");
        return 0;
    }
    std::int64_t seed = 0;
    if (!int_argument(vm, "seed", 0, seed)) {
        return 0;
    }
    random_state(vm).generator.seed(static_cast<std::uint64_t>(seed));
    return 0;
}

int builtin_math_random(VM& vm) {
    if (!expect_arguments(vm, "random", 0)) {
        return 0;
    }
    const double result =
        std::generate_canonical<double, std::numeric_limits<double>::digits>(random_state(vm).generator);
    vm.current_thread()->stack.set_local(0, Value(result));
    return 1;
}

int builtin_math_random_int(VM& vm) {
    if (!expect_arguments(vm, "random_int", 2)) {
        return 0;
    }
    std::int64_t lower = 0;
    std::int64_t upper = 0;
    if (!int_argument(vm, "random_int", 0, lower) || !int_argument(vm, "random_int", 1, upper)) {
        return 0;
    }
    if (lower > upper) {
        math_runtime_error(vm, "random_int", "lower bound must not exceed upper bound");
        return 0;
    }
    std::uniform_int_distribution<std::int64_t> distribution(lower, upper);
    vm.current_thread()->stack.set_local(0, Value(distribution(random_state(vm).generator)));
    return 1;
}

void add_math_function(VM& vm, ClassObject& math, const char* name, CFunction function, std::size_t arity) {
    Value callable = vm.make_c_function(function, arity);
    auto callable_root = vm.gc.root(callable);
    math.set_field(vm.make_string_value(name), callable);
}

void add_random_function(VM& vm, ClassObject& math, const Value& state, const char* name, CFunction function,
    std::size_t arity) {
    Value callable = vm.make_c_function(function, arity, &state, 1);
    auto callable_root = vm.gc.root(callable);
    math.set_field(vm.make_string_value(name), callable);
}

} // namespace

void register_math(VM& vm) {
    const StringValue name = vm.make_string_value(MATH_GLOBAL_NAME);
    auto name_root = vm.gc.root(name.as_value());
    Value math_value = Value::from_class(vm.make_class(name, false));
    auto math_root = vm.gc.root(math_value);
    ClassObject& math = *math_value.as_class();

#define REGISTER_UNARY_FUNCTION(name, function) add_math_function(vm, math, #name, builtin_math_##name, 1);
    ALANG_MATH_UNARY_FUNCTIONS(REGISTER_UNARY_FUNCTION)
#undef REGISTER_UNARY_FUNCTION

#define REGISTER_BINARY_FUNCTION(name, function) add_math_function(vm, math, #name, builtin_math_##name, 2);
    ALANG_MATH_BINARY_FUNCTIONS(REGISTER_BINARY_FUNCTION)
#undef REGISTER_BINARY_FUNCTION

#define REGISTER_CLASSIFICATION_FUNCTION(name, function) add_math_function(vm, math, #name, builtin_math_##name, 1);
    ALANG_MATH_CLASSIFICATION_FUNCTIONS(REGISTER_CLASSIFICATION_FUNCTION)
#undef REGISTER_CLASSIFICATION_FUNCTION

    add_math_function(vm, math, "abs", builtin_math_abs, 1);
    add_math_function(vm, math, "min", builtin_math_fmin, 2);
    add_math_function(vm, math, "max", builtin_math_fmax, 2);
    add_math_function(vm, math, "fma", builtin_math_fma, 3);
    add_math_function(vm, math, "clamp", builtin_math_clamp, 3);
    add_math_function(vm, math, "frexp", builtin_math_frexp, 1);
    add_math_function(vm, math, "modf", builtin_math_modf, 1);
    add_math_function(vm, math, "ldexp", builtin_math_scale<false>, 2);
    add_math_function(vm, math, "scalbn", builtin_math_scale<true>, 2);
    add_math_function(vm, math, "ilogb", builtin_math_ilogb, 1);

    Value random_state_value = Value::from_instance(vm.allocate<RandomStateObject>(vm.object_class));
    auto random_state_root = vm.gc.root(random_state_value);
    add_random_function(vm, math, random_state_value, "seed", builtin_math_seed, 1);
    add_random_function(vm, math, random_state_value, "random", builtin_math_random, 0);
    add_random_function(vm, math, random_state_value, "random_int", builtin_math_random_int, 2);

    math.set_field(vm.make_string_value("pi"), Value(3.141592653589793238462643383279502884));
    math.set_field(vm.make_string_value("e"), Value(2.718281828459045235360287471352662498));
    math.set_field(vm.make_string_value("tau"), Value(6.283185307179586476925286766559005768));
    math.set_field(vm.make_string_value("inf"), Value(std::numeric_limits<double>::infinity()));
    math.set_field(vm.make_string_value("nan"), Value(std::numeric_limits<double>::quiet_NaN()));
    math.frozen = true;
    vm.define_global(MATH_GLOBAL_NAME, math_value);
}

} // namespace alang

#undef ALANG_MATH_UNARY_FUNCTIONS
#undef ALANG_MATH_BINARY_FUNCTIONS
#undef ALANG_MATH_CLASSIFICATION_FUNCTIONS
