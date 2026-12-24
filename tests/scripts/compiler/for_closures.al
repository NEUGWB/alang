fun values(callbacks) {
    var result = array.create()
    for (callback in callbacks) {
        result.push(callback())
    }
    return result.to_string()
}

# Normal iteration closes each binding before the next iterator call.
{
    var callbacks = array.create()
    for (item in range(4)) {
        callbacks.push(fun() { return item })
        test_gc()
    }
    test_gc()
    print(values(callbacks))
}

# Closures in one iteration share a cell, but different iterations do not.
{
    var readers = array.create()
    var writers = array.create()
    for (item in range(3)) {
        readers.push(fun() { return item })
        writers.push(fun(delta) { item = item + delta })
    }
    writers.get(0)(10)
    test_gc()
    print(values(readers))
}

{
    var callbacks = array.create()
    for (item in range(4)) {
        callbacks.push(fun() { return item })
        if (item == 1) {
            continue
        }
        item = item + 10
    }
    print(values(callbacks))
}

{
    var callbacks = array.create()
    for (item in range(5)) {
        callbacks.push(fun() { return item })
        if (item == 2) {
            break
        }
    }
    var a, b, c, d = 100, 200, 300, 400
    test_gc()
    print(values(callbacks))
}

# Both levels of a nested loop, and multiple levels of nested closures.
{
    var callbacks = array.create()
    for (outer in range(2)) {
        for (inner in range(2)) {
            callbacks.push(fun() { return outer * 10 + inner })
        }
    }
    print(values(callbacks))
}

{
    var factories = array.create()
    for (item in range(3)) {
        factories.push(fun() { return fun() { return item } })
    }
    var callbacks = array.create()
    for (factory in factories) {
        callbacks.push(factory())
    }
    factories.clear()
    test_gc()
    print(values(callbacks))
}

fun leave_loop() {
    for (item in range(9, 12)) {
        return fun() { return item }
    }
}
var returned = leave_loop()
test_gc()
print(returned())

# A binding outside the loop must remain shared across all iterations.
{
    var callbacks = array.create()
    var shared = 0
    for (item in range(3)) {
        callbacks.push(fun() { return shared })
        shared = shared + 1
    }
    print(values(callbacks))
}

# The rule also applies to Array and multi-result script iterators, including
# null values and heap strings kept alive only through closed upvalues.
{
    var source = array.create('first captured heap string', null, 'last captured heap string')
    var callbacks = array.create()
    for (item in source) {
        callbacks.push(fun() { return item })
    }
    source.clear()
    test_gc()
    print(values(callbacks))
}

{
    var current = 0
    fun next() {
        current = current + 1
        if (current > 3) {
            return
        }
        if (current == 2) {
            return null, 'captured second value'
        }
        return current
    }
    var callbacks = array.create()
    for (first, second in next) {
        var local = string.format('{0}:{1}', first, second)
        callbacks.push(fun() { return string.format('{0}:{1}:{2}', first, second, local) })
        test_gc()
    }
    test_gc()
    print(values(callbacks))
}

# A suspended iteration keeps an open cell. Resume mutates that same cell;
# advancing to the next iteration creates a distinct captured binding.
{
    var callbacks = array.create()
    var worker = thread.create(fun() {
        for (item in range(2)) {
            callbacks.push(fun() { return item })
            yield
            item = item + 10
        }
    })
    worker.run()
    test_gc()
    print(values(callbacks))
    worker.run()
    test_gc()
    print(values(callbacks))
    worker.run()
    test_gc()
    print(values(callbacks))
    print(worker.error() == null)
}
