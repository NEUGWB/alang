# Native indices may be 32-bit, but script integers and field keys remain 64-bit.
fun expect(condition) {
    if(!condition) {
        error.raise('pointer width regression')
    }
}

var wide = 4_294_967_296
var fields = {0: 'small', wide: 'wide', wide + 1: 'next'}
expect(fields[0] == 'small')
expect(fields[wide] == 'wide')
expect(fields[wide + 1] == 'next')
expect(wide + 1 == 4_294_967_297)

var values = array.create('original')
expect(call(fun() { return values[wide] }) is error)
expect(call(fun() { values[wide] = 'changed' }) is error)
expect(values[0] == 'original')

var data = bytes.create(8)
data.write_i64(0, wide + 1)
expect(data.read_i64(0) == wide + 1)
expect(call(fun() { return data.read_i8(wide) }) is error)
expect(call(fun() { data.write_i8(wide, 0) }) is error)
expect(data.read_i64(0) == wide + 1)

expect('abc'.find('a', wide) == null)
expect('abc'.rfind('c', wide) == 2)
expect('abc'.sub(wide) == '')
expect('aaa'.replace('a', 'b', wide) == 'bbb')

fun inspect_local(parameter) {
    var name, value = debug.getlocal(0, wide)
    expect(name == null and value == null)
    name, value = debug.getlocal(wide, 0)
    expect(name == null and value == null)
    name, value = debug.getlocal(0, wide + 1)
    expect(name == null and value == null)
    name, value = debug.getlocal(0, 0)
    expect(name == 'parameter' and value == parameter)
}
inspect_local(42)

fun make_closure(captured) {
    return fun() {
        var name, value = debug.getupvalue(0, wide)
        expect(name == null and value == null)
        name, value = debug.getupvalue(wide, 0)
        expect(name == null and value == null)
        name, value = debug.getupvalue(0, wide + 1)
        expect(name == null and value == null)
        return captured
    }
}
var closure = make_closure(wide + 1)
expect(closure() == wide + 1)
print('pointer width boundaries OK')
