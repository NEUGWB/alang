fun values(...) {
    return ...
}

var a, b, c = values(1, 2)
print(a)
print(b)
print(c)

fun assign_varargs(...) {
    var first = null
    var second = null
    first, second = ...
    return first, second
}
var assigned_a, assigned_b = assign_varargs(3, 4, 5)
print(assigned_a)
print(assigned_b)

fun ordinary(first, second, third) {
    return first, second, third
}
fun forward_to_ordinary(...) {
    var first, second, third = ordinary(...)
    return first, second, third
}

var d, e, f = forward_to_ordinary(6, 7)
print(d)
print(e)
print(f)
var g, h, i = forward_to_ordinary(8, 9, 10, 11)
print(g)
print(h)
print(i)

var anonymous = fun(...) {
    return ...
}
var j, k = anonymous(12, 13)
print(j)
print(k)

fun tagged(...) {
    return 'tag', ...
}
var tag, l, m, n = tagged(14, 15, 16)
print(tag)
print(l)
print(m)
print(n)
var first_only = tagged(17, 18)
print(first_only)
tagged(19, 20)
