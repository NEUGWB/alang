fun expect_local(index, expected_name, expected_value) {
    var actual_name, actual_value = debug.getlocal(1, index)
    print(actual_name == expected_name)
    print(actual_value == expected_value)
}

fun inspect(parameter) {
    var outer = 'outer'
    expect_local(0, 'parameter', 42)
    expect_local(1, 'outer', 'outer')

    {
        var outer = 'inner'
        expect_local(0, 'parameter', 42)
        expect_local(1, 'outer', 'outer')
        expect_local(2, 'outer', 'inner')
    }

    {
        var left = 11
        expect_local(2, 'left', 11)
    }
    {
        var right = 22
        expect_local(2, 'right', 22)
    }

    for (item in array.create(7)) {
        expect_local(2, 'item', 7)
    }

    class LocalClass {}
    expect_local(2, 'LocalClass', LocalClass)

    var missing_name, missing_value = debug.getlocal(0, 99)
    print(missing_name == null)
    print(missing_value == null)

    var missing_frame_name, missing_frame_value = debug.getlocal(99, 0)
    print(missing_frame_name == null)
    print(missing_frame_value == null)
}

inspect(42)

var anonymous = fun(argument) {
    var name, value = debug.getlocal(0, 0)
    print(name == 'argument')
    print(value == 81)
}
anonymous(81)

fun expect_upvalue(index, expected_name, expected_value) {
    var actual_name, actual_value = debug.getupvalue(1, index)
    print(actual_name == expected_name)
    print(actual_value == expected_value)
}

fun inspect_open_upvalues() {
    var first = 'open'
    var second = 12
    fun nested() {
        # expect_upvalue itself is the first captured value in nested.
        expect_upvalue(1, 'first', first)
        expect_upvalue(2, 'second', second)
        first = 'changed'
        expect_upvalue(1, 'first', 'changed')

        var missing_name, missing_value = debug.getupvalue(0, 99)
        print(missing_name == null)
        print(missing_value == null)
    }
    nested()
    print(first == 'changed')
}
inspect_open_upvalues()

fun inspect_forwarded_upvalue() {
    var ancestor = 88
    fun middle() {
        fun inner() {
            expect_upvalue(1, 'ancestor', ancestor)
        }
        expect_upvalue(1, 'ancestor', ancestor)
        inner()
    }
    middle()
}
inspect_forwarded_upvalue()

fun make_closed_upvalue() {
    var captured_name_longer_than_fourteen = 'closed'
    return fun() {
        expect_upvalue(1, 'captured_name_longer_than_fourteen', captured_name_longer_than_fourteen)
    }
}
var inspect_closed_upvalue = make_closed_upvalue()
inspect_closed_upvalue()
