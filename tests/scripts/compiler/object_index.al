var identity = {}
var value = {
    42: 'integer',
    'name': 'first',
    true: 'boolean',
    identity: 'identity',
    'callback': fun() { return 42 },
}

print(value[40 + 2])
value['name'] = 'second'
print(value.name)
value.name = 'third'
print(value['name'])
print(value[true])
print(value[identity])
print(value['callback']())

class Base {}
Base[100] = 'base static'
class Child extends Base {}

var instance = new Child
instance[1] = 'instance'
instance['style'] = 'bracket'
instance.style = 'dot'
print(instance[1])
print(instance['style'])
print(Child[100])

var dynamic = {
    .stored: 0,
    .__get: fun(self, key) { return key + 1 },
    .__set: fun(self, key, assigned) { self.stored = key + assigned },
}
print(dynamic[4])
dynamic[6] = 7
print(dynamic.stored)

var receiver = {1: 'original receiver'}
var original_receiver = receiver
fun replace_receiver() {
    receiver = {1: 'new receiver'}
    return 1
}
print(receiver[replace_receiver()])

var key = 1
var keyed = {}
fun replace_key() {
    key = 2
    return 'original key'
}
keyed[key] = replace_key()
print(keyed[1])
