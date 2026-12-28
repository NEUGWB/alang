#include "alang/vm.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>

using namespace alang;

namespace {

constexpr std::int64_t EXPECTED_RESULT = -1000000;
constexpr int SAMPLES = 9;

struct Variant {
    const char* name;
    bool immediate_arithmetic;
    bool direct_test;
    bool integer_binary;
};

constexpr std::array<Variant, 6> VARIANTS{{
    {"compiler-equivalent", false, false, false},
    {"immediate-arithmetic", true, false, false},
    {"direct-tests", false, true, false},
    {"integer-binary", false, false, true},
    {"immediate+tests", true, true, false},
    {"all-int-fast-paths", true, true, true},
}};

class IntegerLoopVM {
public:
    explicit IntegerLoopVM(Variant variant) {
        CompiledUnitBuilder builder;
        FunctionPrototype& function = builder.function_prototypes.front();
        function.stack_size = 4;
        function.constants = {Value::null(), Value(std::int64_t{2000000})};
        auto& code = function.code;

        // Match the current compiler's declaration initialization, including
        // its redundant null loads, so the baseline is the actual 22-opcode loop.
        code.push_back(iLoadConst(0, 0));
        code.push_back(iLoadInt(0, 0));
        code.push_back(iLoadConst(1, 0));
        code.push_back(iLoadInt(1, 0));

        const int loop = static_cast<int>(code.size());
        if (variant.direct_test) {
            code.push_back(iTestLtIntK(1, 1));
        } else {
            code.push_back(iLoadConst(2, 1));
            code.push_back(iLt(2, 1, 2));
            code.push_back(iTestFalse(2));
        }
        const int jump_exit = static_cast<int>(code.size());
        code.push_back(iJump(0));

        if (variant.immediate_arithmetic) {
            code.push_back(iModI(2, 1, 2));
        } else {
            code.push_back(iLoadInt(2, 2));
            code.push_back(iMod(2, 1, 2));
        }
        if (variant.direct_test) {
            code.push_back(iTestEqInt(2, 0));
        } else {
            code.push_back(iLoadInt(3, 0));
            code.push_back(iEq(2, 2, 3));
            code.push_back(iTestFalse(2));
        }
        const int jump_odd = static_cast<int>(code.size());
        code.push_back(iJump(0));

        code.push_back(variant.integer_binary ? iAddInt(0, 0, 1) : iAdd(0, 0, 1));
        const int jump_join = static_cast<int>(code.size());
        code.push_back(iJump(0));
        const int odd = static_cast<int>(code.size());
        code.push_back(variant.integer_binary ? iSubInt(0, 0, 1) : iSub(0, 0, 1));
        const int join = static_cast<int>(code.size());

        if (variant.immediate_arithmetic) {
            code.push_back(iAddI(1, 1, 1));
        } else {
            code.push_back(iLoadInt(2, 1));
            code.push_back(iAdd(1, 1, 2));
        }
        code.push_back(iJump(loop));
        const int finish = static_cast<int>(code.size());
        code.push_back(iReturnValue(0));
        code.push_back(iReturnValues(0, 0));

        code[static_cast<std::size_t>(jump_exit)] = iJump(finish);
        code[static_cast<std::size_t>(jump_odd)] = iJump(odd);
        code[static_cast<std::size_t>(jump_join)] = iJump(join);
        instruction_count = code.size();

        CompiledUnit* unit = vm.pack_compiled_unit(builder);
        auto unit_root = vm.gc.root(unit);
        vm.current_thread()->stack.push(vm.make_function(unit, 0));
    }

    std::int64_t run() {
        Stack& stack = vm.current_thread()->stack;
        const int function_slot = stack.size();
        stack.push(stack.at(0));
        if (!vm.call(function_slot)) {
            throw std::runtime_error(vm.current_thread()->error.trace_text());
        }
        if (stack.size() != function_slot + 1 || !stack.at(function_slot).is_int()) {
            throw std::runtime_error("integer loop returned an invalid result");
        }
        const std::int64_t result = stack.at(function_slot).as_int();
        stack.truncate(function_slot);
        return result;
    }

    std::size_t code_size() const { return instruction_count; }

private:
    VM vm;
    std::size_t instruction_count{0};
};

double measure(IntegerLoopVM& loop) {
    const auto start = std::chrono::steady_clock::now();
    const std::int64_t result = loop.run();
    const auto end = std::chrono::steady_clock::now();
    if (result != EXPECTED_RESULT) {
        throw std::runtime_error("integer loop returned the wrong sum");
    }
    return std::chrono::duration<double, std::milli>(end - start).count();
}

double median(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

} // namespace

int main() {
    try {
        IntegerLoopVM baseline(VARIANTS[0]);
        IntegerLoopVM immediates(VARIANTS[1]);
        IntegerLoopVM tests(VARIANTS[2]);
        IntegerLoopVM binary(VARIANTS[3]);
        IntegerLoopVM combined(VARIANTS[4]);
        IntegerLoopVM all(VARIANTS[5]);
        std::array<IntegerLoopVM*, VARIANTS.size()> loops{{&baseline, &immediates, &tests, &binary, &combined, &all}};
        std::array<std::vector<double>, VARIANTS.size()> samples;

        for (IntegerLoopVM* loop : loops) {
            if (loop->run() != EXPECTED_RESULT) {
                throw std::runtime_error("warm-up returned the wrong sum");
            }
        }
        for (int sample = 0; sample < SAMPLES; ++sample) {
            for (std::size_t offset = 0; offset < loops.size(); ++offset) {
                const std::size_t index = (offset + static_cast<std::size_t>(sample)) % loops.size();
                samples[index].push_back(measure(*loops[index]));
            }
        }

        const double baseline_median = median(samples[0]);
        for (std::size_t index = 0; index < loops.size(); ++index) {
            const double elapsed = median(samples[index]);
            std::printf("%-23s %2zu instructions  median=%8.3f ms  change=%+6.2f%%\n", VARIANTS[index].name,
                loops[index]->code_size(), elapsed, (elapsed / baseline_median - 1.0) * 100.0);
        }
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "benchmark failed: %s\n", error.what());
        return 1;
    }
}
