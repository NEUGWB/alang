fun values() {
    return 10, 20, 30
}

fun empty() {
    return
}

fun pair(a, b) {
    return a, b
}

print(values())
print((values()))
print(1, values())
print(values(), 7)
print(empty())
print((empty()))
print(pair(values()))
print(pair(empty()))
print(pair(5, values()))
print(array.create(values()).to_string())

class Receiver {
    fun take(self, a, b) {
        return a, b
    }
}
var receiver = new Receiver
print(receiver.take(values()))

var callback = {.take: pair}
print(callback.take(values()))

var callable = {.__call: fun(self, a, b) { return a, b }}
print(callable(values()))

fun forward(...) {
    return ...
}
print(forward(values()))

var target = fun(...) { return ... }
fun change_target() {
    target = fun(...) { return 99 }
    return 1, 2
}
print(target(change_target()))
print(target(values()))
