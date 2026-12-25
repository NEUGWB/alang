var exported = import('../compiler/import_exports.al')

fun make_adder(offset) {
    return fun(value) {
        return value + offset
    }
}

var extra = 0
class Box {
    fun value(self) {
        return self.number + extra
    }
}

var box = new Box
box.number = make_adder(2)(40)
print(exported.label)
print(box.value())
var executable, binary, argument = ...
print(argument)
