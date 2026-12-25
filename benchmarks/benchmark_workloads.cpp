#include "alang/vm.h"
#include "stdlib/stdlib.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {

struct Workload {
    const char* name;
    const char* script;
    std::int64_t expected;
};

constexpr std::array<Workload, 5> workloads{{
    {"integer-loop", "integer_loop.al", -1000000},
    {"function-calls", "function_calls.al", 500002500000LL},
    {"closure-upvalue", "closure_upvalue.al", 500000500000LL},
    {"object-method", "object_method.al", 125000250000LL},
    {"array-push-get", "array_push_get.al", 124999750000LL},
}};

constexpr int sample_count = 5;

void run_workload(const Workload& workload) {
    alang::VM vm;
    alang::register_standard_library(vm);

    const std::filesystem::path path =
        std::filesystem::path(__FILE__).parent_path() / "scripts" / workload.script;
    const int slot = vm.loadfile(path.string());
    const alang::Value chunk = vm.current_thread()->stack.at(slot);
    vm.retain_host_value(chunk);

    std::array<double, sample_count> milliseconds{};
    for (int run = -1; run < sample_count; ++run) {
        vm.current_thread()->stack.set_at(slot, chunk);
        const auto begin = std::chrono::steady_clock::now();
        const bool called = vm.call(slot);
        const auto end = std::chrono::steady_clock::now();

        if (!called) {
            throw std::runtime_error(std::string(workload.name) + ": " +
                                     std::string(vm.current_thread()->error.message()));
        }
        const alang::Value& result = vm.current_thread()->stack.at(slot);
        if (!result.is_int() || result.as_int() != workload.expected) {
            throw std::runtime_error(std::string(workload.name) + ": unexpected result");
        }
        if (run >= 0) {
            milliseconds[static_cast<std::size_t>(run)] =
                std::chrono::duration<double, std::milli>(end - begin).count();
        }
    }

    std::sort(milliseconds.begin(), milliseconds.end());
    std::printf("%-18s result=%lld  median=%.3f ms  min=%.3f ms  max=%.3f ms\n", workload.name,
        static_cast<long long>(workload.expected), milliseconds[sample_count / 2], milliseconds.front(),
        milliseconds.back());
    vm.release_host_value(chunk);
}

} // namespace

int main() {
    try {
        for (const Workload& workload : workloads) {
            run_workload(workload);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "benchmark failed: %s\n", error.what());
        return 1;
    }
    return 0;
}
