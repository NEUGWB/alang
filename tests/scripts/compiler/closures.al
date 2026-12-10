fun callWhileOpen(start) {
    var value = start
    fun add(step) {
        value = value + step
        return value
    }
    var first = add(2)
    return first + add(3)
}

fun makeCounter(start) {
    var value = start
    fun counter(step) {
        value = value + step
        return value
    }
    return counter
}

fun makeShared(start) {
    var value = start
    fun increment() {
        value = value + 1
        return value
    }
    fun read() {
        return value
    }
    fun run() {
        increment()
        return read()
    }
    return run
}

fun level1(a) {
    fun level2(b) {
        fun level3(c) {
            fun level4() {
                a = a + b + c
                return a
            }
            return level4
        }
        return level3
    }
    return level2
}

fun keepFirstParameter(value) {
    fun get() {
        return value
    }
    return get
}

print(callWhileOpen(10))
var firstCounter = makeCounter(10)
var secondCounter = makeCounter(100)
print(firstCounter(2))
print(firstCounter(3))
print(secondCounter(1))
var shared = makeShared(20)
print(shared())
print(shared())
var l2 = level1(1)
var l3 = l2(2)
var l4 = l3(3)
print(l4())
print(l4())
var get = keepFirstParameter(42)
print(get())
return firstCounter, secondCounter, shared, l4, get
