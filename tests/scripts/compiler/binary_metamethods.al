class Item {}
Item.__lt = fun(left, right) {
    return left.key < right.key
}
Item.__le = fun(left, right) {
    return left.key <= right.key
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
print(first == second)
print(first != second)
print(first > lower)
print(first >= second)

class RightOnly {}
RightOnly.__lt = fun(left, right) {
    return left < 8
}
RightOnly.__le = fun(left, right) {
    return left <= 7
}
RightOnly.__eq = fun(left, right) {
    return left == 7
}
var right = new RightOnly
print(7 < right)
print(7 <= right)
print(7 == right)
print(7 != right)
print(right > 7)
print(right >= 7)

right.__lt = fun(left, right) {
    return false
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
