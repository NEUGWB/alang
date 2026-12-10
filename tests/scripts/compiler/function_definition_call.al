fun add(left, right) {
    return left + right
}
fun four(value) {
    return add(add(value, value), add(value, value))
}
fun apply(operation, left, right) {
    return operation(left, right)
}
var alias = add
print(add)
print(add(20, 22))
print(alias(3, 4))
print(four(5))
print(apply(add, 8, 9))
print(add == alias)
return add
