#include "compiler.h"

#include <chrono>
#include <cstdio>

using namespace alang;

int main() {
    StatementList program = Parser(R"(
fun fib(n) {
    if ( n <= 1 ) {
        return n
    }
    return fib(n - 1) + fib(n - 2)
}

var result = fib(31)
)").parse_program();

    VM vm;
    Compiler compiler(vm); 
    compiler.compile(program);
    const int result_slot = compiler.variable_slot("result");
    compiler.finish();

    dump_bytecode(vm);

    const auto begin = std::chrono::steady_clock::now();
    vm.run();
    const auto end = std::chrono::steady_clock::now();

    if (!vm.error.empty()) {
        std::fprintf(stderr, "VM error: %s\n", vm.error.c_str());
        return 1;
    }
    if (!vm.stack.local(result_slot).is_int() ||
        vm.stack.local(result_slot).as_int() != 1346269) {
        std::fprintf(stderr, "unexpected fib(31) result\n");
        return 1;
    }

    const double milliseconds =
        std::chrono::duration<double, std::milli>(end - begin).count();
    std::printf(
        "fib(31) = %lld\nvm.run() = %.3f ms\n",
        static_cast<long long>(vm.stack.local(result_slot).as_int()),
        milliseconds);
    return 0;
}
