print(true ? 'yes' : 'no')
print(false ? 'yes' : 'no')
print(null ? 1 : 2)
print('' ? 1 : 2)
print('text' ? 1 : 2)
print(false or true ? 10 : 20)
print(false ? 1 : true ? 2 : 3)
print(true ? false ? 1 : 2 : 3)

var calls = 0
fun choose(value) {
    calls += 1
    return value
}
print(true ? choose(11) : choose(12))
print(calls)
print(false ? choose(13) : choose(14))
print(calls)

var result = true ? 3 : 4
result = false ? 5 : 6
print(result)
print((true ? 1 : 2) + 3)

class Base {}
Base.__bool = fun(self) { return self.enabled }
class Child extends Base {}
var item = new Child
item.enabled = false
print(item ? 'on' : 'off')
item.enabled = true
print(item ? 'on' : 'off')
item.__bool = fun(self) { return false }
print(!item)
item.__not = fun(self) { return false }
print(!item)
if (!item) { print('wrong') } else { print('not override') }

var plain = {}
print(plain ? 1 : 2)
plain.__bool = fun(self) { return false }
print(plain ? 1 : 2)
print(plain and true)
plain.__bool = fun(self) { return true }
print(plain or false)

class ClassValue {}
ClassValue.__bool = fun(self) { return false }
print(ClassValue ? 1 : 2)

var iterations = 0
var running = {.__bool: fun(self) { return iterations < 2 }}
while (running) { iterations += 1 }
print(iterations)

var truthy = {.__bool: fun(self) { return true }}
var falsy = {.__bool: fun(self) { return false }}
print(array.create(1, 2).find_if(fun(value) { return value == 2 ? truthy : falsy }))
var sortable = array.create(3, 1, 2)
sortable.sort(fun(left, right) { return left < right ? truthy : falsy })
print(sortable.to_string())

fun many() { return 8, 9 }
var first, second = true ? many() : 0
print(first, second)
