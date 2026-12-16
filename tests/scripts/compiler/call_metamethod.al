class BaseCallable {}
BaseCallable.__call = fun(self, value) {
    return string.concat(self.prefix, value)
}

class ChildCallable extends BaseCallable {}
var inherited = new ChildCallable
inherited.prefix = 'base:'
print(inherited('value'))

inherited.__call = fun(self, value) {
    return string.concat('object:', value)
}
print(inherited('override'))

var variadic = new ChildCallable
variadic.prefix = 'var:'
variadic.__call = fun(...) {
    var self, first, second = ...
    return string.concat(self.prefix, first), second
}
var first, second = variadic('a', 'b')
print(first)
print(second)

fun forward(...) {
    var first, second = variadic(...)
    return first, second
}
var forwarded_first, forwarded_second = forward('c', 'd')
print(forwarded_first)
print(forwarded_second)

class NativeCallable {}
NativeCallable.__call = native_callable
var native = new NativeCallable
print(native('native'))
