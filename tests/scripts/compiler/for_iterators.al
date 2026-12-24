fun make_iterator(limit) {
    var current = 0
    return fun() {
        current = current + 1
        if (current > limit) {
            return
        }
        return current, current * 10, current * 100
    }
}

for (alpha, beta in make_iterator(3)) {
    print(alpha)
    print(beta)
}

for (item in make_iterator(2)) {
    print(item)
}

fun make_nullable_iterator() {
    var current = 0
    return fun() {
        current = current + 1
        if (current == 1) {
            return null
        }
        if (current == 2) {
            return 9
        }
        return
    }
}

for (nullable in make_nullable_iterator()) {
    print(nullable)
}

for (first, second, third, fourth in make_iterator(1)) {
    print(first)
    print(second)
    print(third)
    print(fourth)
}

var total = 0
for (number in make_iterator(6)) {
    if (number == 2) {
        continue
    }
    if (number == 5) {
        break
    }
    total = total + number
}
print(total)

class BaseIterator {}
BaseIterator.__call = fun(self) {
    self.current = self.current + 1
    if (self.current == 4) {
        return
    }
    return self.current, self.current * 10
}

class DerivedIterator extends BaseIterator {}
var object_iterator = new DerivedIterator
object_iterator.current = 0
for (arbitrary, companion in object_iterator) {
    if (arbitrary == 1) {
        object_iterator.__call = fun(self) { return }
    }
    print(arbitrary)
    print(companion)
}

var iterator_factory_calls = 0
class ScriptIterable {}
ScriptIterable.__iter = fun(self) {
    iterator_factory_calls = iterator_factory_calls + 1
    var current = self.first
    var last = self.last
    return fun() {
        if (current > last) {
            return
        }
        var result = current
        current = current + 1
        return result
    }
}

var script_iterable = new ScriptIterable
script_iterable.first = 4
script_iterable.last = 6
for (script_value in script_iterable) {
    print(script_value)
}
print(iterator_factory_calls)

var array_values = array.create('array-first', null, 'array-last')
for (array_value in array_values) {
    print(array_value)
}

var nested_values = array.create(1, 2)
var nested_count = 0
for (outer in nested_values) {
    for (inner in nested_values) {
        nested_count = nested_count + 1
    }
}
print(nested_count)

for (native_value in native_iterator) {
    print(native_value)
}
