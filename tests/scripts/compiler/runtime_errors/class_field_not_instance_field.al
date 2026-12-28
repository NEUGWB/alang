class Item {}
Item.value = 2
var item = new Item
freeze(item)
print(item.value)
