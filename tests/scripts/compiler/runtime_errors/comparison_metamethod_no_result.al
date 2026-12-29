class Item {}
Item.__cmp = fun(left, right) {}
var item = new Item
print(item <= 1)
