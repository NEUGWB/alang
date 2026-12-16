var first = object.create()
var second = object.create()

first.value = 40
first.stored = 0
first.present = null
first.callback = fun(value) {
    return value + 2
}

print(first.value)
print(first.present)
print(first.callback(40))
print(first == first)
print(first == second)
print(type(first) == object)
print(first is object)

first.__get = fun(self, name) {
    return string.concat('missing:', name)
}
first.__call = fun(self, value) {
    return self.value + value
}
first.__add = fun(self, value) {
    return self.value + value
}
first.__set = fun(self, name, value) {
    self.stored = value * 2
}

print(first.unknown)
first.unknown = 21
print(first.stored)
print(first(2))
print(first + 3)

return first, second
