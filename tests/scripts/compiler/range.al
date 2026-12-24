# Bounds are half-open; each call creates a single-pass integer iterator.
print(array.from(range(5)).to_string())
print(array.from(range(2, 5)).to_string())
print(array.from(range(-3, 4, 2)).to_string())
print(array.from(range(5, 0, -2)).to_string())
print(array.from(range(0)).to_string())
print(array.from(range(-3)).to_string())
print(array.from(range(3, 3)).to_string())
print(array.from(range(3, 0)).to_string())
print(array.from(range(0, 3, -1)).to_string())
print(array.from(range(0, 5, 9)).to_string())
print(array.from(range(4, -1, -9)).to_string())
print(array.from(range(9_007_199_254_740_992, 9_007_199_254_740_995)).to_string())

fun result_count(...) {
    return array.create(...).size()
}

var iterator = range(3)
print(type(iterator) == type(print))
print(iterator())
print(array.from(iterator).to_string())
print(array.from(iterator).to_string())
# An ordinary argument expression adjusts zero results to one null.
print(result_count(iterator()))
print(iterator() == null)

var first = range(2)
var second = range(2)
print(first())
print(second())
print(first())
print(second())

var total = 0
for (value in range(6)) {
    if (value == 2) {
        continue
    }
    if (value == 4) {
        break
    }
    total = total + value
}
print(total)

var nested_count = 0
for (outer in range(2)) {
    for (inner in range(3)) {
        nested_count = nested_count + 1
    }
}
print(nested_count)

var factory_calls = 0
fun make_iterator() {
    factory_calls = factory_calls + 1
    return range(2)
}
for (item in make_iterator()) {}
print(factory_calls)

# The header sees the outer binding, and the loop variable does not escape.
var shadow = range(3)
var sum = 0
for (shadow in shadow) {
    sum = sum + shadow
}
print(sum)
print(result_count(shadow()))

var missing_count = 0
for (value, missing in range(2)) {
    if (missing == null) {
        missing_count = missing_count + 1
    }
}
print(missing_count)

var collected = array.create(9)
collected.extend(range(3))
print(collected.to_string())
