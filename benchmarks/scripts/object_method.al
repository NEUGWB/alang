# Method dispatch and dynamic field reads/writes.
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
