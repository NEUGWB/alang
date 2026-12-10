fun increment(value) {
    return value + 1
}

fun makeReplacement(delta) {
    fun replacement(receiver, value) {
        return receiver.value + value + delta
    }
    return replacement
}

class Counter {
    fun init(self, value, callback) {
        self.value = value
        self.callback = callback
        return self
    }

    fun add(self, step) {
        self.value = self.value + step
        return self.value
    }

    fun callCallback(self, value) {
        return self.callback(value)
    }

    fun makeReader(self) {
        fun read() {
            return self.value
        }
        return read
    }
}

var Alias = Counter
Counter.kind = 'counter'
Alias.kind = 'shared'
Counter.combine = fun(left, right) {
    return left + right
}
var first = new Alias
var second = new Counter
print(Counter)
print(first)
print(Alias == Counter)
print(Counter.kind)
print(Alias.combine(20, 22))
print(first == first)
print(first == second)
first.init(10, increment)
second.init(10, increment)
print(first.value)
first.value = 1
print(first.add(4))
print(first.value)
print(second.value)
print(first.callCallback(41))
print(!first)
var reader = first.makeReader()
first.value = 8
print(reader())
first.extra = 'dynamic'
print(first.extra)
print(Counter.kind)
first.add = makeReplacement(1)
print(first.add(41))
print(second.add(1))

fun makeAccumulatorClass(offset) {
    class Accumulator {
        fun init(self, start) {
            self.value = start
        }

        fun add(self, step) {
            self.value = self.value + step + offset
            return self.value
        }
    }
    return Accumulator
}

var Generated = makeAccumulatorClass(10)
var generated = new Generated
generated.init(2)
Generated = null
print(generated.add(3))
print(generated.value)
return Counter, first, second
