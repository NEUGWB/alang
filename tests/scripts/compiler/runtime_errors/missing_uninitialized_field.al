class Item {
    fun init(self) { self.called = true }
}
var item = new Item
freeze(item)
print(item.called)
