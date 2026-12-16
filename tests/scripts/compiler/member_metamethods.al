class Dynamic {
    fun method(self) {
        return 7
    }
}

var from_class = new Dynamic
var from_object = new Dynamic
from_class.stored = 0
from_class.present = null
from_object.stored = 0
from_object.__get = fun(self, name) {
    return 20
}
from_object.__set = fun(self, name, value) {
    self.stored = value * 2
}

Dynamic.__get = fun(self, name) {
    if (name == 'callback') {
        return fun() {
            return 9
        }
    }
    return 10
}
Dynamic.__set = fun(self, name, value) {
    self.stored = value
}

print(from_class.missing)
print(from_object.missing)
print(from_class.present)
print(from_class.method())

from_class.unknown = 42
from_object.unknown = 21
print(from_class.stored)
print(from_object.stored)

from_class.method = fun(self) {
    return 8
}
print(from_class.method())

print(from_class.callback())
