var plain = object.set_weak({1: 42}, true, false)
print(object.weak_mode(plain))
gc()
print(plain[1])

class Example {}
var instance = new Example
object.set_weak(instance, false, true)
print(object.weak_mode(instance))

object.set_weak(Example, true, true)
print(object.weak_mode(Example))
return plain, instance, Example
