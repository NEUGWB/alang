class Item {}
Item.__cmp = fun(left, right) {
    if (left.key < right.key) {
        return -17
    }
    if (left.key > right.key) {
        return 23
    }
    return 0
}
Item.__eq = fun(left, right) {
    return left.key == right.key
}
Item.create = fun(key, label) {
    var item = new Item
    item.key = key
    item.label = label
    return item
}

var first = Item.create(2, 'first-two')
var lower = Item.create(1, 'lower')
var second = Item.create(2, 'second-two')

print(first < lower)
print(first <= second)
print(first < second)
print(first >= second)
print(first == second)
print(first != second)
print(first > lower)
print(first >= second)

class RightOnly {}
RightOnly.__cmp = fun(left, right) {
    if (left is RightOnly) {
        if (right < 8) {
            return 10
        }
        if (right > 8) {
            return -10
        }
        return 0
    }
    if (left < 8) {
        return -7
    }
    if (left > 8) {
        return 7
    }
    return 0
}
RightOnly.__eq = fun(left, right) {
    if (left is RightOnly) {
        return right == 8
    }
    return left == 8
}
var right = new RightOnly
print(7 < right)
print(7 <= right)
print(8 == right)
print(7 != right)
print(right > 7)
print(right >= 8)

right.__cmp = fun(left, right) {
    return 0
}
print(7 < right)

var numbers = array.create(3, 1, 2)
numbers.sort()
print(numbers.get(0))
print(numbers.get(1))
print(numbers.get(2))

var items = array.create(first, lower, second)
items.sort()
print(items.get(0).label)
print(items.get(1).label)
print(items.get(2).label)

print([1, 2] < [1, 3])
print([1, 2] <= [1, 2])
print([1, 2] > [1, 1])
print([1, 2] >= [1, 2])
