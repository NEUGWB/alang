var values = array.create()
print(values)
print(values.size())
values.push('first')
values.push(fun() { return 'callback' })
class Item {}
var item = new Item
item.name = 'object'
values.push(item)
values.resize(5)
print(values.size())
print(values.get(3))
print(values.get(4))
print(values.get(2).name)
values.set(2, 'third')
var alias = values
alias.set(0, 'changed')
print(values.get(0))
var callback = values.get(1)
print(callback())
values.resize(2)
print(values.size())
print(values.get(1)())
values.clear()
print(values.size())
array.push(values, 'explicit native')
print(values.get(0))
var native_get = array.get
print(native_get(values, 0))
