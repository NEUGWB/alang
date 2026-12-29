fun check(condition) {
    if (!condition) { error.raise('array/object API check failed') }
}

var a = array.create(10, null, 30)
check(a[0] == 10)
check(a[1] == null)
a[0] = 99
check(a.get(0) == 99)
a.set(2, 42)
check(a[2] == 42)
check(a.to_string() == '[99, null, 42]')
check(call(fun() { return a[-1] }) is error)
check(call(fun() { return a[3] }) is error)
check(call(fun() { a[3] = 10 }) is error)
check(a.size() == 3)
check(call(fun() { return a[0.0] }) is error)
# Non-integer keys are ordinary dynamic fields, distinct from element slots.
a[0.0] = 'float key'
a.name = 'named array'
a[null] = 12
check(a[0.0] == 'float key')
check(a.name == 'named array')
check(a[null] == 12)
check(!object.has(a, 0))
object.raw_set(a, 0, 'shadow')
check(a[0] == 'shadow')
check(a.get(0) == 99)
check(object.erase(a, 0))
check(a[0] == 99)
freeze(a)
check(call(fun() { a[0] = 100 }) is error)
check(call(fun() { object.raw_set(a, 'x', 1) }) is error)
check(call(fun() { object.erase(a, 'name') }) is error)
unfreeze(a)
a[1] = 'updated'
check(a.get(1) == 'updated')

var key = {}
var fields = {.a: null, 42: 'int', '42': 'text', null: 'null key'}
object.raw_set(fields, key, key)
check(object.has(fields, 'a'))
check(!object.has(fields, 'missing'))
check(object.raw_get(fields, 'missing') == null)
check(object.raw_get(fields, key) == key)
check(object.raw_set(fields, 'a', 7) == fields)
check(object.erase(fields, 'a'))
check(!object.erase(fields, 'a'))
check(!object.has(fields, 'a'))
check(call(object.has, 42, 'x') is error)
check(call(object.has, fields) is error)
check(call(object.raw_get, fields, 'x', 1) is error)
check(call(object.raw_set, fields, 'x') is error)
check(call(object.erase, fields) is error)
check(call(object.keys, 42) is error)
check(call(object.items) is error)
check(object.has(object, 'keys') and object.has(object, 'items'))
check(!object.has(fields, 'keys') and !object.has(fields, 'items'))
check(fields.keys == null and fields.items == null)

var getter_calls = 0
var setter_calls = 0
var proxy = {
    .__get: fun(self, name) { getter_calls = getter_calls + 1; return 42 },
    .__set: fun(self, name, value) {
        setter_calls = setter_calls + 1
        object.raw_set(self, name, value)
    },
}
check(proxy.absent == 42)
check(!object.has(proxy, 'absent'))
check(object.raw_get(proxy, 'absent') == null)
object.raw_set(proxy, 'raw', 10)
check(object.erase(proxy, 'raw'))
check(getter_calls == 1 and setter_calls == 0)
proxy.written = 9
check(proxy.written == 9 and setter_calls == 1)
check(object.erase(proxy, '__get'))
check(proxy.absent == null)
# Prime the missing cache, then add/delete/re-add the metamethod.
object.raw_set(proxy, '__get', fun(self, name) { return 55 })
check(proxy.absent == 55)
object.erase(proxy, '__get')
check(proxy.absent == null)
object.raw_set(proxy, '__get', fun(self, name) { return 56 })
check(proxy.absent == 56)
object.erase(proxy, '__set')
proxy.direct = 2
check(setter_calls == 1)
object.raw_set(proxy, '__set', fun(self, name, value) { object.raw_set(self, name, value + 1) })
proxy.adjusted = 3
check(proxy.adjusted == 4)

class Base { fun method(self) { return 1 } }
Base.static_value = 4
Base.__get = fun(self, name) { return 5 }
class Child extends Base {}
var child = new Child
check(Child.static_value == 4)
check(!object.has(Child, 'static_value'))
check(!object.has(Child, 'method'))
check(object.raw_get(Child, 'method') == null)
check(!object.erase(Child, 'static_value'))
check(child.missing == 5)
object.raw_set(child, '__get', fun(self, name) { return 6 })
check(child.missing == 6)
object.erase(child, '__get')
check(child.missing == 5)
object.erase(Base, '__get')
check(child.missing == null)
object.raw_set(Base, '__get', fun(self, name) { return 7 })
check(child.missing == 7)

# Snapshots survive source mutation and collection, including GC object keys.
var source = {.a: null, .b: 2, .c: 'long value held by the iterator snapshot'}
var keys = object.keys(source)
var items = object.items(source)
object.erase(source, 'a')
source.b = 999
source.d = 4
source = null
host_collect()
var count = 0
for (name in keys) {
    check(name == 'a' or name == 'b' or name == 'c')
    count = count + 1
}
check(count == 3)
var restored = {}
for (name, value in items) { restored[name] = value }
check(object.has(restored, 'a') and restored.a == null)
check(restored.b == 2)
check(restored.c == 'long value held by the iterator snapshot')

var object_keys = object.items({{}: {.data: 'retained through snapshot'}})
host_collect()
count = 0
for (name, value in object_keys) {
    check(name is object)
    check(value.data == 'retained through snapshot')
    count = count + 1
}
check(count == 1)
# A null key is a real result, not the zero-result end marker.
count = 0
for (name, value in object.items({null: null})) {
    check(name == null and value == null)
    count = count + 1
}
check(count == 1)
count = 0
for (name in object.keys({})) { count = count + 1 }
check(count == 0)
for (name in object.keys(restored)) {
    object.erase(restored, name)
    restored.new_field = 1
}
check(restored.new_field == 1)

return true
