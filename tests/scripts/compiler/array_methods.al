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
print(generated.to_string())

print(array.from([1, null, 3]).to_string())
print(array.from({0: 'a', 1: null, 3: 'later'}).to_string())
print(array.from({}).to_string())

var custom = {0: 99, .__iter: fun(self) { return make_iterator(2) }}
print(array.from(custom).to_string())

var calls = 0
var callable = {0: 99, .__call: fun(self) {
    calls += 1
    if (calls > 1) {
        return
    }
    return 7
}}
print(array.from(callable).to_string())
print(call(fun() { array.from({0: 3, .__iter: null}) }) is error)

var source = array.create(10, 20)
var copied = array.from(source)
print(copied.to_string())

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
print(from_range.to_string())

var values = array.create(1)
values.extend(range)
print(values.to_string())
values.extend(values)
print(values.to_string())
values.push(5)
print(values.pop())
print(values.to_string())

print(values.find(2))
print(values.find(9))
print(values.find_if(fun(value) { return value > 3 }))

values.insert(0, 0)
values.insert(5, 99)
values.insert(values.size(), 100)
print(values.to_string())
print(values.remove_at(5))
print(values.to_string())
print(values.remove_if(fun(value) { return value % 2 == 0 }))
print(values.to_string())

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

var descending = array.create(4, 1, 3, 2)
descending.sort(fun(left, right) { return left > right })
print(descending.to_string())

var sequence = array.create(1, 2)
var equal_sequence = array.create(1, 2)
var prefix = array.create(1)
var greater_sequence = array.create(1, 3)
print(sequence == equal_sequence)
print(sequence != equal_sequence)
print(prefix < sequence)
print(sequence < greater_sequence)
print(greater_sequence > sequence)
print(sequence <= equal_sequence)
print(sequence >= equal_sequence)
print(sequence == array.create(1, 2, 0))
print(sequence == 1)
print(1 == sequence)
print(array.create(sequence) < array.create(greater_sequence))

var key_calls = 0
var words = array.create('bbb', 'a', 'cc', 'dd', 'e')
words.sort_by(fun(value) {
    key_calls = key_calls + 1
    return value.size()
})
print(words.to_string())
print(key_calls)

var keyed_numbers = array.create(2, 4, 1, 3)
keyed_numbers.sort_by(fun(value) { return -value })
print(keyed_numbers.to_string())

var recursive_left = array.create()
recursive_left.push(recursive_left)
var recursive_right = array.create()
recursive_right.push(recursive_right)
print(recursive_left == recursive_right)
print(recursive_left < recursive_right)
