fun pair() {
    return 10, 20
}

fun noValues() {
    return
}

var effects = 0
fun mark(value) {
    effects = effects + 1
    return value
}

fun makeSwap() {
    var left = 'left'
    var right = 'right'
    fun swap() {
        left, right = right, left
        return left, right
    }
    return swap
}

class ResultPair {
    fun values(self) {
        return 30, 40
    }
}

var a = 1
var b = 2
var c = 3
a, b = b, a
print(a)
print(b)

a, b = pair()
print(a)
print(b)

a = pair()
print(a)

a, b, c = pair()
print(a)
print(b)
print(c)

a, b = 1, 2, 3
print(a)
print(b)

a, b, c = 7
print(a)
print(b)
print(c)

a, b, c = 1, pair()
print(a)
print(b)
print(c)

a, b = pair(), mark(99)
print(a)
print(b)

a = 42, mark(100)
print(a)
print(effects)

a, b = noValues()
print(a)
print(b)

var swap = makeSwap()
a, b = swap()
print(a)
print(b)

var resultPair = new ResultPair
a, b = resultPair.values()
print(a)
print(b)
