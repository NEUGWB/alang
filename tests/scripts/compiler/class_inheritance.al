class Base {
    fun inherited(self, value) {
        return string.concat(self.prefix, value)
    }

    fun selected(self) {
        return 'base'
    }
}
Base.kind = 'base static'

class Middle extends Base {
    fun selected(self) {
        return 'middle'
    }
}

class Child extends Middle {}
var child = new Child
child.prefix = 'child:'
print(child.inherited('method'))
print(child.selected())
print(Base.selected(child))
print(Child.selected(child))
var inherited = Base.inherited
print(inherited(child, 'explicit'))
print(Child.kind)

Child.kind = 'child static'
print(Child.kind)
print(Base.kind)
Base.late = 'late static'
print(Child.late)

child.inherited = fun(receiver, value) {
    return string.concat(receiver.prefix, value)
}
print(child.inherited('override'))

child.callback = fun(value) {
    return value
}
print(child.callback('callback'))

return Base, Middle, Child, child
