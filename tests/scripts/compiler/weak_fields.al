var plain = object.set_weak({}, true, false)
var key = {}
plain[key] = 42
print(object.weak_mode(plain))
gc()
print(plain[key])

class Example {}
var instance = new Example
object.set_weak(instance, false, true)
print(object.weak_mode(instance))

print(call(fun() { object.set_weak(Example, true, true) }) is error)
print(object.weak_mode(Example))
print(call(fun() { plain[1] = 42 }) is error)
print(call(fun() { object.raw_set(plain, 'name', 42) }) is error)
print(call(fun() { instance.name = 7 }) is error)
print(call(fun() { object.set_weak({1: 42}, true, false) }) is error)
print(call(fun() { object.set_weak({1: null}, false, true) }) is error)
return plain, instance, Example
