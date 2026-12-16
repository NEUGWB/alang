fun make_iterator(limit) {
    var current = 0
    return fun() {
        current = current + 1
        if (current > limit) {
            return
        }
        return current, current * 10
    }
}

var generated = array.from(make_iterator(3))
print(generated.tostring())

var source = array.create(10, 20)
var copied = array.from(source)
print(copied.tostring())

class Range {}
Range.__iter = fun(self) {
    var current = self.first
    var last = self.last
    return fun() {
        if (current > last) {
            return
        }
        var value = current
        current = current + 1
        return value, value * 10
    }
}

var range = new Range
range.first = 2
range.last = 4
var from_range = array.from(range)
print(from_range.tostring())

var values = array.create(1)
values.extend(range)
print(values.tostring())
values.extend(values)
print(values.tostring())
values.push(5)
print(values.pop())
print(values.tostring())

print(values.find(2))
print(values.find(9))
print(values.find_if(fun(value) { return value > 3 }))

values.insert(0, 0)
values.insert(5, 99)
values.insert(values.size(), 100)
print(values.tostring())
print(values.remove_at(5))
print(values.tostring())
print(values.remove_if(fun(value) { return value % 2 == 0 }))
print(values.tostring())

class Box {}
Box.__eq = fun(left, right) {
    return left.value == right.value
}
var boxes = array.create()
boxes.push(new Box)
boxes.get(0).value = 1
var matching = new Box
matching.value = 1
boxes.push(matching)
var search = new Box
search.value = 1
print(boxes.find(search))
