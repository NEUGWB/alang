# Run with: .\build\alang_release.exe .\benchmarks\benchmark_workloads.al
# Matches benchmark_workloads.lua: fresh state per call, one warmup, five samples.
# Compilation and output are outside the timed regions.

fun integer_loop() {
    var sum = 0
    var i = 0
    while (i < 2000000) {
        if (i % 2 == 0) {
            sum = sum + i
        } else {
            sum = sum - i
        }
        i = i + 1
    }
    return sum
}

fun function_calls() {
    fun add3(a, b, c) {
        return a + b + c
    }

    var sum = 0
    var i = 0
    while (i < 1000000) {
        sum = sum + add3(i, 1, 2)
        i = i + 1
    }
    return sum
}

fun closure_upvalue() {
    fun make_counter() {
        var value = 0
        return fun() {
            value = value + 1
            return value
        }
    }

    var next_value = make_counter()
    var sum = 0
    var i = 0
    while (i < 1000000) {
        sum = sum + next_value()
        i = i + 1
    }
    return sum
}

fun object_method() {
    class Counter {
        fun step(self, delta) {
            self.value = self.value + delta
            return self.value
        }
    }

    var counter = new Counter
    counter.value = 0
    var sum = 0
    var i = 0
    while (i < 500000) {
        sum = sum + counter.step(1)
        i = i + 1
    }
    return sum
}

fun array_push_get() {
    var values = array.create()
    var i = 0
    while (i < 500000) {
        values.push(i)
        i = i + 1
    }

    var sum = 0
    i = 0
    while (i < 500000) {
        sum = sum + values.get(i)
        i = i + 1
    }
    return sum
}

fun run_workload(name, run, expected) {
    var samples = array.create()
    var trial = 0
    while (trial < 6) {
        var start = time.now()
        var result = run()
        var elapsed_ms = (time.now() - start) * 1000
        if (result != expected) {
            error.raise(string.format('{0}: unexpected result {1}', name, result))
        }
        if (trial > 0) {
            samples.push(elapsed_ms)
        }
        trial = trial + 1
    }

    samples.sort()
    print(string.format('{0} result={1} median={2} ms min={3} ms max={4} ms',
        name, expected, samples.get(2), samples.get(0), samples.get(4)))
}

run_workload('integer-loop', integer_loop, -1000000)
run_workload('function-calls', function_calls, 500002500000)
run_workload('closure-upvalue', closure_upvalue, 500000500000)
run_workload('object-method', object_method, 125000250000)
run_workload('array-push-get', array_push_get, 124999750000)
