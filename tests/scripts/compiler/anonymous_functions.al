var add = fun(left, right) {
    return left + right
}

var makeAdder = fun(base) {
    return fun(value) {
        return base + value
    }
}

var factorial = fun(n) {
    if (n <= 1) {
        return 1
    }
    return n * factorial(n - 1)
}

fun apply(operation, value) {
    return operation(value)
}

print(add(20, 22))
var addTen = makeAdder(10)
print(addTen(5))
print(factorial(5))
print(apply(fun(value) { return value + 1 }, 8))
print(fun(value) { return value * 2 }(21))
