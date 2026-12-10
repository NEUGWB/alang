fun pair() {
    return 10, 20
}

var effects = 0
fun mark(value) {
    effects = effects + 1
    return value
}

var a, b = pair()
print(a)
print(b)

var c, d, e = pair()
print(c)
print(d)
print(e)

var f, g = 1, 2, mark(99)
print(f)
print(g)
print(effects)

var h, i = i, h
print(h)
print(i)
