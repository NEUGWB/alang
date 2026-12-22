class Base {
    fun run(self, value) { return self.start + value }
}
class Child extends Base {}
Base.__get = fun(self, name) {
    if (name == 'missing') {
        return fun(value) { return 40 + value }
    }
    return 100
}

var inherited = new Child
inherited.start = 40
var overridden = new Child
overridden.start = 40
overridden.run = fun(self, value) { return self.start + value + 1 }

var callable = {
    .start: 40,
    .__call: fun(self, value) { host_collect(); return self.start + value },
}
var callable_override = new Child
callable_override.start = 40
callable_override.run = {
    .extra: 10,
    .__call: fun(self, receiver, value) { return self.extra + receiver.start + value },
}
var plain = {.run: fun(value) { return 40 + value }}
var object_callback = {.run: callable}
class StaticBase {}
StaticBase.run = callable
class StaticChild extends StaticBase {}

var dynamic = {.__get: fun(self, key) {
    host_collect()
    if (key == 'run') { return fun(value) { return 40 + value } }
    if (key == 'callable') {
        return {.__call: fun(self, value) { host_collect(); return 40 + value }}
    }
    if (key == 'bad') { return 0 }
    if (key == 'fail') { return 1 / 0 }
    return null
}}
var field_first = {.run: plain.run, .__get: fun(self, key) { return 1 / 0 }}
var null_field = {.run: null, .__get: dynamic.__get}
var invalid_call = {.run: {.__call: 42}}
var native = {.run: host_double}

fun via_varargs(...) { return object_callback.run(...) }

return {
    .inherited: {.target: inherited, .invoke: fun(value) { return inherited.run(value) }},
    .overridden: {.target: overridden, .invoke: fun(value) { return overridden.run(value) }},
    .override_object: {.target: callable_override, .invoke: fun(value) { return callable_override.run(value) }},
    .plain: {.target: plain, .invoke: fun(value) { return plain.run(value) }},
    .callable: {.target: object_callback, .invoke: fun(value) { return object_callback.run(value) }},
    .static: {.target: StaticChild, .invoke: fun(value) { return StaticChild.run(value) }},
    .dynamic: {.target: dynamic, .invoke: fun(value) { return dynamic.run(value) }},
    .dynamic_callable: {.target: dynamic, .invoke: fun(value) { return dynamic.callable(value) }},
    .inherited_get: {.target: inherited, .invoke: fun(value) { return inherited.missing(value) }},
    .field_first: {.target: field_first, .invoke: fun(value) { return field_first.run(value) }},
    .native: {.target: native, .invoke: fun(value) { return native.run(value) }},
    .varargs: {.target: object_callback, .invoke: via_varargs},
    .null_field: {.target: null_field, .invoke: fun() { return null_field.run() }},
    .invalid_call: {.target: invalid_call, .invoke: fun() { return invalid_call.run() }},
    .bad: {.target: dynamic, .invoke: fun() { return dynamic.bad() }},
    .fail: {.target: dynamic, .invoke: fun() { return dynamic.fail() }},
}
