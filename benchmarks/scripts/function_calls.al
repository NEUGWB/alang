# Fixed-arity calls, argument passing, and one return value.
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
