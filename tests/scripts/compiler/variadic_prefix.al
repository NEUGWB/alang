fun f(...) {
    print(...)
}

fun f1(a, b, ...) {
    f(a, b, ...)
}

fun f2(...) {
    f(...)
}

f2(1, 2, 3, 4)
f1(5, 6, 7, 8)
f1(9)
f1()

fun capture(a, b, ...) {
    var first, second = ...
    return a, b, first, second
}
print(capture(10, 11, 12, 13, 14))
print(capture(15))

fun tail(first, ...) {
    return ...
}
print(array.create(tail(24)).size())
print(tail(25, 26, 27))

var anonymous = fun(first, ...) => array.create(first, ...)
print(anonymous(16, 17, 18).to_string())
var arrow = (first, second, ...) => array.create(first, second, ...)
print(arrow(19, 20, 21).to_string())

class Relay {
    fun send(self, prefix, ...) {
        print(prefix, self.name, ...)
    }
}
var relay = new Relay
relay.name = 'relay'
relay.send('method', 22, 23)
relay.send('empty')
