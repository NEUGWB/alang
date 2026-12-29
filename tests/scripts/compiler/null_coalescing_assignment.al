fun check(condition, message) {
    if (!condition) { error.raise(message) }
}

var calls = 0
fun fallback() { calls += 1; return 42 }

var value = null
value ??= fallback()
value ??= fallback()
check(value == 42 and calls == 1, 'local assignment must skip a non-null value')

value = false
value ??= fallback()
check(value == false and calls == 1, 'false is not null')
value = ''
value ??= fallback()
check(value == '' and calls == 1, 'empty string is not null')

fun make_keeper() {
    var captured = null
    return fun () {
        captured ??= fallback()
        return captured
    }
}
var keeper = make_keeper()
check(keeper() == 42 and keeper() == 42 and calls == 2, 'captured variable must be assigned once')

var own = {}
own.missing ??= fallback()
own.missing ??= fallback()
check(own.missing == 42 and calls == 3, 'missing mutable field must be written once')

var getter_calls = 0
var setter_calls = 0
var proxy = {.stored: null}
proxy.__get = fun (self, key) { getter_calls += 1; return self.stored }
proxy.__set = fun (self, key, replacement) { setter_calls += 1; self.stored = replacement }
proxy.missing ??= fallback()
proxy.missing ??= fallback()
check(proxy.stored == 42 and getter_calls == 2 and setter_calls == 1 and calls == 4,
      'member getter and setter must only run when needed')

var receiver_calls = 0
var key_calls = 0
var target = {'x': null}
fun receiver() { receiver_calls += 1; return target }
fun key() { key_calls += 1; return 'x' }
receiver()[key()] ??= fallback()
receiver()[key()] ??= fallback()
check(target.x == 42 and receiver_calls == 2 and key_calls == 2 and calls == 5,
      'receiver and key must each be evaluated once')

var first = {'x': null}
var second = {'x': 99}
var selected = first
var selected_key = 'x'
fun change_target() {
    selected = second
    selected_key = 'y'
    return 7
}
selected[selected_key] ??= change_target()
check(first.x == 7 and second.x == 99 and !object.has(second, 'y'),
      'right side must not change the selected receiver or key')

var values = [null, false]
values[0] ??= 5
values[1] ??= fallback()
check(values[0] == 5 and values[1] == false and calls == 5, 'array index must use null only')

var fixed = freeze({.value: 8})
fixed.value ??= fallback()
check(fixed.value == 8 and calls == 5, 'non-null frozen field must not be written')
check(call(fun () { fixed.missing ??= fallback() }) is error and calls == 5,
      'missing frozen field must still fail before evaluating the right side')

class Base {}
Base.shared = 11
class Child extends Base {}
Child.shared ??= fallback()
check(Child.shared == 11 and !object.has(Child, 'shared') and calls == 5,
      'inherited class field must not be shadowed when non-null')
