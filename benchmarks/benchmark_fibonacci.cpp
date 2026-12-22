#include "alang/compiler.h"
#include "alang/vm.h"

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
return result
)")
                                .parse_program();

    VM vm;
    Compiler compiler(vm);
    const int result_slot = compiler.compile(program);

    dump_bytecode(vm);

    const auto begin = std::chrono::steady_clock::now();
    const bool called = vm.call(result_slot);
    const auto end = std::chrono::steady_clock::now();

    if (!called) {
        std::fprintf(stderr, "VM error: %s\n", vm.current_thread()->error.message().data());
        return 1;
    }
    if (!vm.current_thread()->stack.at(result_slot).is_int() ||
        vm.current_thread()->stack.at(result_slot).as_int() != 1346269) {
        std::fprintf(stderr, "unexpected fib(31) result\n");
        return 1;
    }

    const double milliseconds = std::chrono::duration<double, std::milli>(end - begin).count();
    std::printf("fib(31) = %lld\nvm.call() = %.3f ms\n",
        static_cast<long long>(vm.current_thread()->stack.at(result_slot).as_int()), milliseconds);
    return 0;
}
