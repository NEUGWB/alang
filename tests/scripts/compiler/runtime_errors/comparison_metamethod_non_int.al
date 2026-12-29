class Item {}
Item.__cmp = fun(left, right) {
    return true
}
var item = new Item
print(item < 1)
