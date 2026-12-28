var number = 10
number += 5
number -= 3
number *= 2
print(number)
number = 7
number /= 2
print(number)
number = 7.0
number /= 2
print(number)
number = 17
number //= 5
print(number)
number %= 2
print(number)

var bits = 5
bits &= 3
bits |= 8
bits ~= 3
bits <<= 1
bits >>= 2
print(bits)

fun make_counter() {
    var count = 2
    fun advance() {
        count += 3
        return count
    }
    return advance
}
var advance = make_counter()
print(advance())
print(advance())

fun update_old_value() {
    var value = 10
    fun replace() {
        value = 100
        return 2
    }
    value += replace()
    return value
}
print(update_old_value())

var holder = {.value: 5}
holder.value += 2
holder['value'] *= 3
print(holder.value)
print(call(fun() { holder.value /= 0 }) is error)
print(holder.value)

class Base {}
Base.count = 4
class Child extends Base {}
Child.count += 3
print(Child.count)
print(Base.count)

var receiver_calls = 0
var key_calls = 0
var rhs_calls = 0
var target = {.value: 5}
fun target_once() {
    receiver_calls += 1
    return target
}
fun key_once() {
    key_calls += 1
    return 'value'
}
fun rhs() {
    rhs_calls += 1
    target.value = 100
    return 7
}
target_once()[key_once()] += rhs()
print(target.value)
print(receiver_calls)
print(key_calls)
print(rhs_calls)

var original = {.value: 5}
var replacement = {.value: 90}
var selected = original
fun change_receiver() {
    selected = replacement
    return 2
}
selected.value += change_receiver()
print(original.value)
print(replacement.value)

var selected_key = 'left'
var keyed = {'left': 3, 'right': 90}
fun change_key() {
    selected_key = 'right'
    return 4
}
keyed[selected_key] += change_key()
print(keyed.left)
print(keyed.right)

var dynamic = {.stored: 4}
dynamic.__get = fun(self, key) { return self.stored }
dynamic.__set = fun(self, key, value) { self.stored = value }
dynamic.missing += 3
print(dynamic.stored)

class NumberBox {}
NumberBox.__add = fun(left, right) { return left.value + right }
var boxed = new NumberBox
boxed.value = 4
var aggregate = {.item: boxed}
aggregate.item += 5
print(aggregate.item)

var values = array.create(4)
values[0] += 3
print(values[0])
