fun expect_error(invoke, message) {
    var result = call(invoke)
    if (!(result is error)) {
        error.raise('expected a range error')
    }
    if (result.message != message) {
        error.raise(result.message)
    }
}

expect_error(fun() { return range() }, 'range expects 1..3 arguments')
expect_error(fun() { return range(1, 2, 3, 4) }, 'range expects 1..3 arguments')
expect_error(fun() { return range(null) }, 'range argument 0 must be int')
expect_error(fun() { return range(1.0) }, 'range argument 0 must be int')
expect_error(fun() { return range(false) }, 'range argument 0 must be int')
expect_error(fun() { return range(0, '3') }, 'range argument 1 must be int')
expect_error(fun() { return range(0, 3, 1.0) }, 'range argument 2 must be int')
expect_error(fun() { return range(0, 3, null) }, 'range argument 2 must be int')
expect_error(fun() { return range(0, 3, 0) }, 'range step must not be zero')
expect_error(fun() { return range(0, 0, 0) }, 'range step must not be zero')
print('range errors ok')
