var computed = 40
var identity = object.create()
var value = {
    .a: 'dot',
    'b': 'quoted',
    computed + 2: 'integer',
    42.0: 'float',
    true: 'boolean',
    identity: 'identity',
    .a: 'overwritten',
}

print(value.a)
print(value.b)

var previous = {.tag: 'old'}
previous = {.captured: previous}
print(previous.captured.tag)

var direct = {
    .__set: fun(self, name, assigned) { print('setter') },
    .x: 7,
}
print(direct.x)
return value, identity
