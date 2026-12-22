fun check(condition) {
    if (!condition) { error.raise('native helper check failed') }
}

check(native_tools.sum(1, 2, 3) == 6)
check(native_tools.sum() == 0)
check(call(native_tools.sum, 1, 'bad') is error)
var left, right = native_tools.pair(10, 20)
check(left == 20 and right == 10)
check(call(native_tools.pair, 10) is error)
check(call(native_tools.pair, 10, 20, 30) is error)
check(native_tools.echo('short') == 'short')
check(native_tools.echo('longer than fourteen bytes') == 'longer than fourteen bytes')
check(call(native_tools.echo, false) is error)
check(native_tools.count() == 41)
check(native_tools.count() == 42)
var box = native_tools.create()
check(box is NativeBox)
check(box.add(2) == 42)
check(box.add(1) == 43)
check(call(NativeBox.add, {}, 2) is error)
check(call(NativeBox.add) is error)
check(call(fun() { return box.add() }) is error)
host_collect()
check(box.add(0) == 43)
return true
