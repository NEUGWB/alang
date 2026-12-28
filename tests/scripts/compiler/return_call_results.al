fun values() {
    return 1, 2, 3
}

fun forward() {
    return values()
}
var a, b, c = forward()
print(a == 1 and b == 2 and c == 3)

fun prefixed() {
    return 9, values()
}
var d, e, f, g = prefixed()
print(d == 9 and e == 1 and f == 2 and g == 3)

fun arithmetic() {
    return values() * 2
}
var product, extra = arithmetic()
print(product == 2 and extra == null)

fun grouped() {
    return (values())
}
var first, second = grouped()
print(first == 1 and second == null)

fun nonfinal() {
    return values(), 9
}
var first_result, last_result, missing = nonfinal()
print(first_result == 1 and last_result == 9 and missing == null)

var object = {.run: values}
fun forward_member() {
    return object.run()
}
var member_a, member_b, member_c = forward_member()
print(member_a == 1 and member_b == 2 and member_c == 3)

class Provider {
    fun give(self) {
        return 4, 5
    }
}
var provider = new Provider
fun forward_method() {
    return provider.give()
}
var method_a, method_b = forward_method()
print(method_a == 4 and method_b == 5)

fun forward_native() {
    return call(values)
}
var native_a, native_b, native_c = forward_native()
print(native_a == 1 and native_b == 2 and native_c == 3)

fun forward_captured() {
    var captured = 5
    fun inner() {
        return captured, captured + 1
    }
    return inner()
}
var captured_a, captured_b = forward_captured()
print(captured_a == 5 and captured_b == 6)

var grouped_a, grouped_b = (values())
print(grouped_a == 1 and grouped_b == null)
