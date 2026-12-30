fun collect(...) {
    return array.create(...)
}

var values = [1, null, 3]
print(collect(values.unpack()).to_string())
print(collect('prefix', values.unpack()).to_string())
print(collect(values.unpack(), 'suffix').to_string())
print(collect((values.unpack())).to_string())
print(collect([].unpack()).size())

var first, second, third, fourth = values.unpack()
print(first, second, third, fourth)
print(values.unpack())

var many = []
for (index in range(300)) {
    many.push(index)
}
print(collect(many.unpack()).size())
print(collect(many.unpack()).get(299))

fun forward(...) {
    return collect(...)
}
print(forward(many.unpack()).size())

fun count(first, ...) {
    return array.create(...).size(), first
}
print(count(many.unpack()))

class Relay {
    fun collect(self, ...) {
        return array.create(...)
    }
}
var relay = new Relay
print(relay.collect(many.unpack()).size())
print(relay.collect(9, values.unpack()).to_string())

fun forward_member(...) {
    return relay.collect(...)
}
print(forward_member(many.unpack()).size())

fun invalid() {
    return values.unpack(1)
}
print(call(invalid) is error)
