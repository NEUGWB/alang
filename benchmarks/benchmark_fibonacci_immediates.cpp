#include "alang/vm.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <stdexcept>
#include <vector>

using namespace alang;

namespace {

constexpr std::int64_t EXPECTED_RESULT = 1346269;
constexpr int SAMPLES = 15;

class FibonacciVM {
public:
    explicit FibonacciVM(bool use_load_int) {
        vm.function_prototypes.emplace_back();
        FunctionPrototype& root = vm.function_prototypes.front();
        FunctionPrototype& fib = vm.function_prototypes.back();
        root.stack_size = 2;
        fib.arity = 1;
        fib.stack_size = 4;

        if (use_load_int) {
            fib.code = {
                iLoadInt(1, 1),
                iLe(1, 0, 1),
                iTestFalse(1),
                iJump(5),
                iReturnValue(0),
                iLoadConst(2, 0),
                iLoadInt(1, 1),
                iSub(1, 0, 1),
                iCallValue(1, 2, 1),
                iAdjustResults(1, 1),
                iLoadConst(3, 0),
                iLoadInt(2, 2),
                iSub(2, 0, 2),
                iCallValue(2, 3, 1),
                iAdjustResults(2, 1),
                iAdd(1, 1, 2),
                iReturnValue(1),
            };
        } else {
            fib.constants = {
                Value::null(),
                Value(static_cast<std::int64_t>(1)),
                Value(static_cast<std::int64_t>(2)),
            };
            fib.code = {
                iLoadConst(1, 1),
                iLe(1, 0, 1),
                iTestFalse(1),
                iJump(5),
                iReturnValue(0),
                iLoadConst(2, 0),
                iLoadConst(1, 1),
                iSub(1, 0, 1),
                iCallValue(1, 2, 1),
                iAdjustResults(1, 1),
                iLoadConst(3, 0),
                iLoadConst(2, 2),
                iSub(2, 0, 2),
                iCallValue(2, 3, 1),
                iAdjustResults(2, 1),
                iAdd(1, 1, 2),
                iReturnValue(1),
            };
        }

        const Value fibonacci = vm.make_function(vm.host_unit, 1);
        if (use_load_int) {
            fib.constants = {fibonacci};
        } else {
            fib.constants[0] = fibonacci;
        }
        root.constants = {fibonacci};
        if (use_load_int) {
            root.code = {
                iLoadConst(0, 0),
                iLoadInt(1, 31),
                iCallValue(1, 0, 1),
                iAdjustResults(1, 1),
                iReturnValue(1),
            };
        } else {
            root.constants.push_back(Value(static_cast<std::int64_t>(31)));
            root.code = {
                iLoadConst(0, 0),
                iLoadConst(1, 1),
                iCallValue(1, 0, 1),
                iAdjustResults(1, 1),
                iReturnValue(1),
            };
        }

        function = vm.make_function(vm.host_unit, 0);
        vm.add_host_root(&function);
    }

    ~FibonacciVM() { vm.remove_host_root(&function); }

    std::int64_t run() {
        Stack& stack = vm.current_thread()->stack;
        const int function_slot = stack.size();
        stack.push(function);
        if (!vm.call(function_slot)) {
            throw std::runtime_error(vm.current_thread()->error.c_str());
        }
        const int result_slot = function_slot;
        if (!stack.at(result_slot).is_int()) {
            throw std::runtime_error("fib(31) returned a non-integer value");
        }
        const std::int64_t result = stack.at(result_slot).as_int();
        stack.truncate(result_slot);
        return result;
    }

private:
    VM vm;
    Value function{Value::null()};
};

double measure(FibonacciVM& fibonacci) {
    const auto begin = std::chrono::steady_clock::now();
    const std::int64_t result = fibonacci.run();
    const auto end = std::chrono::steady_clock::now();
    if (result != EXPECTED_RESULT) {
        throw std::runtime_error("unexpected fib(31) result");
    }
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

double median(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

void print_stats(const char* name, const std::vector<double>& samples) {
    const double minimum = *std::min_element(samples.begin(), samples.end());
    const double maximum = *std::max_element(samples.begin(), samples.end());
    const double average = std::accumulate(samples.begin(), samples.end(), 0.0) / samples.size();
    std::printf("%-10s median=%8.3f ms average=%8.3f ms range=%8.3f-%8.3f ms\n", name, median(samples), average,
        minimum, maximum);
}

} // namespace

int main() {
    try {
        FibonacciVM generic(false);
        FibonacciVM load_int(true);

        // Warm stack storage and call-frame capacity before timing.
        if (generic.run() != EXPECTED_RESULT || load_int.run() != EXPECTED_RESULT) {
            std::fprintf(stderr, "unexpected warm-up result\n");
            return 1;
        }

        std::vector<double> generic_samples;
        std::vector<double> load_int_samples;
        generic_samples.reserve(SAMPLES);
        load_int_samples.reserve(SAMPLES);
        for (int sample = 0; sample < SAMPLES; ++sample) {
            if ((sample & 1) == 0) {
                generic_samples.push_back(measure(generic));
                load_int_samples.push_back(measure(load_int));
            } else {
                load_int_samples.push_back(measure(load_int));
                generic_samples.push_back(measure(generic));
            }
        }

        print_stats("generic", generic_samples);
        print_stats("load-int", load_int_samples);
        const double improvement = (1.0 - median(load_int_samples) / median(generic_samples)) * 100.0;
        std::vector<double> paired_improvements;
        paired_improvements.reserve(SAMPLES);
        for (int sample = 0; sample < SAMPLES; ++sample) {
            paired_improvements.push_back((1.0 - load_int_samples[static_cast<std::size_t>(sample)] /
                                                     generic_samples[static_cast<std::size_t>(sample)]) *
                                          100.0);
        }
        std::printf("median-ratio improvement: %.2f%%\npaired median improvement: %.2f%%\n", improvement,
            median(paired_improvements));
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "benchmark failed: %s\n", error.what());
        return 1;
    }
}
