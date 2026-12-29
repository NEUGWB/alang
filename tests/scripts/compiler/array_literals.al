var evaluations = 0
fun next_value() {
    evaluations += 1
    return evaluations
}

var values = [next_value(), next_value() * 10, [3, 4], {.name: 'item'},]
print(values[0])
print(values[1])
print(values[2][1])
print(values[3].name)
print(evaluations)
print(type(values) == array)
var visited = 0
for (element in [2, null, 3]) { visited += 1 }
print(visited)

values[1] += 5
print(values[1])
print(object.has(values, '0'))

var empty = []
empty.push('first')
print(empty[0])

var nested = {.items: [7, 8]}
print(nested.items[1])
print([9, 10][0])

return values, empty
