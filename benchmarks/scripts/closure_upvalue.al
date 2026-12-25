# Repeated reads and writes through a captured upvalue.
fun make_counter() {
    var value = 0
    return fun() {
        value = value + 1
        return value
    }
}

var next = make_counter()
var sum = 0
var i = 0
while (i < 1000000) {
    sum = sum + next()
    i = i + 1
}
return sum
