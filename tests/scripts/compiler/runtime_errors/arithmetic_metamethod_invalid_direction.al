class Vector {}
Vector.create = fun(x) {
    var vector = new Vector
    vector.x = x
    return vector
}
Vector.__div = fun(vector, scalar) {
    return vector.x / scalar
}

var vector = Vector.create(4)
print(2 / vector)
