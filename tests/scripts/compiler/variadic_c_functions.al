fun create_array(...) {
    return array.create('prefix', ...)
}
var direct = create_array(1, 2, 3)
print(direct.size())
print(direct.get(0))
print(direct.get(3))

class Collector {
    fun collect(...) {
        return array.create(...)
    }
    fun relay(...) {
        var self, first, second = ...
        return self.collect(first, second)
    }
}
var collector = new Collector
var method_values = collector.collect(4, 5, 6)
print(method_values.size())
print(method_values.get(0))
print(method_values.get(3))
var relayed = collector.relay(7, 8)
print(relayed.size())
print(relayed.get(0))
print(relayed.get(1))

fun preserve_outer(...) {
    var first, second = ...
    var nested = collector.collect('nested')
    var after = array.create(...)
    return first, second, after
}
var before_first, before_second, after = preserve_outer(9, 10)
print(before_first)
print(before_second)
print(after.size())
print(after.get(0))
print(after.get(1))

fun forward_to_sub(...) {
    return 'abcd'.sub(...)
}
print(forward_to_sub(1, 3))
