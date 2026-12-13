class Vector {}
Vector.create = fun(x, y) {
    var vector = new Vector
    vector.x = x
    vector.y = y
    return vector
}
Vector.__add = fun(left, right) {
    return Vector.create(left.x + right.x, left.y + right.y)
}
Vector.__sub = fun(left, right) {
    return Vector.create(left.x - right.x, left.y - right.y)
}
Vector.__mul = fun(scalar, vector) {
    return Vector.create(scalar * vector.x, scalar * vector.y)
}
Vector.__div = fun(vector, scalar) {
    return Vector.create(vector.x / scalar, vector.y / scalar)
}
Vector.__idiv = fun(vector, scalar) {
    return Vector.create(vector.x // scalar, vector.y // scalar)
}
Vector.__mod = fun(left, right) {
    return Vector.create(left.x % right.x, left.y % right.y)
}

fun printVector(vector) {
    print(vector.x)
    print(vector.y)
}

var left = Vector.create(20, 15)
var right = Vector.create(6, 4)
printVector(left + right)
printVector(left - right)
printVector(3 * left)
printVector(left / 2)
printVector(left // 6)
printVector(left % right)

class RightOperand {}
RightOperand.__add = fun(left, right) {
    return left + right.value
}
var rightOperand = new RightOperand
rightOperand.value = 7
print(5 + rightOperand)
