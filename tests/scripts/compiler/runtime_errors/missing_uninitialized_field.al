class Item {
    fun init(self) { self.called = true }
}
var item = new Item
print(item.called)
