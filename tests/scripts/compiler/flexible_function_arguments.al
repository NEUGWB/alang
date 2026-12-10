fun take3(first, second, third) {
    return first, second, third
}

var a, b, c = take3(1, 2)
print(a)
print(b)
print(c)

var d, e, f = take3(3, 4, 5, 6)
print(d)
print(e)
print(f)

class Picker {
    fun pick(self, first, second) {
        return self.label, first, second
    }
}
var picker = new Picker
picker.label = 'tag'
var g, h, i = picker.pick(7)
print(g)
print(h)
print(i)
var j, k, l = picker.pick(8, 9, 10)
print(j)
print(k)
print(l)

print()
print('first', 'ignored')
