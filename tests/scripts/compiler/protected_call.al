fun pair(left, right) {
    return left, right
}

var left, right = call(pair, 40, 2)
print(left)
print(right)

var empty = call(fun() {})
print(empty == null)

var escaped = null
fun fail_with_capture() {
    var captured = 'still alive'
    escaped = fun() { return captured }
    error.raise('protected failure')
}

var caught = call(fail_with_capture)
print(caught is error)
print(caught.message)
print(escaped())

var missing_error = call()
print(missing_error is error)
