var standaloneValue = 'standalone-outer'
{
    var standaloneValue = 'standalone-inner'
    print(standaloneValue)
}
print(standaloneValue)

var standaloneClosure = null
{
    var captured = 'standalone-captured'
    standaloneClosure = fun() { return captured }
}
print(standaloneClosure())

var value = 'outer'
if (true) {
    var value = 'if'
    print(value)
}
print(value)

var initialized = 'outer-init'
if (true) {
    var initialized = initialized
    print(initialized)
}
print(initialized)

if (false) {
    var sibling = 'if'
    print(sibling)
}
elseif (true) {
    var sibling = 'elseif'
    print(sibling)
}
else {
    var sibling = 'else'
    print(sibling)
}

fun parameterShadow(value) {
    if (true) {
        var value = 'inner'
        print(value)
    }
    return value
}
print(parameterShadow('parameter'))

var escaped = null
if (true) {
    var captured = 40
    escaped = fun(step) {
        captured = captured + step
        return captured
    }
}
print(escaped(1))
print(escaped(1))

var factorial = null
if (true) {
    fun localFactorial(n) {
        if (n <= 1) {
            return 1
        }
        return n * localFactorial(n - 1)
    }
    factorial = localFactorial
}
print(factorial(5))

var first = null
var second = null
var iteration = 0
while (iteration < 2) {
    var captured = iteration
    if (iteration == 0) {
        first = fun() { return captured }
        iteration = iteration + 1
        continue
    }
    second = fun() { return captured }
    iteration = iteration + 1
}
print(first())
print(second())

var stopped = null
while (true) {
    var captured = 'break'
    stopped = fun() { return captured }
    break
}
print(stopped())
