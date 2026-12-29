fun check(condition, message) {
    if (!condition) { error.raise(message) }
}

var double = x => x * 2
var add = (left, right) => left + right
var answer = () => 42
check(double(21) == 42 and add(20, 22) == 42 and answer() == 42,
      'shorthand arrows must accept zero, one, and multiple parameters')

var make_adder = base => value => base + value
check(make_adder(10)(5) == 15, 'nested arrows must capture outer parameters')
check((value => value + 1)(41) == 42, 'parenthesized arrow must be callable')
check((double)(21) == 42 and (20 + 1) * 2 == 42,
      'ordinary grouped expressions must retain their meaning')

fun values() { return 7, 8 }
var forward = () => values()
var first, second = forward()
check(first == 7 and second == 8, 'arrow return must forward multiple results')

var first_only = () => (values())
var one, missing = first_only()
check(one == 7 and missing == null, 'parenthesized call must remain single-valued')

var forward_args = (...) => add(...)
check(forward_args(20, 22) == 42, 'variadic shorthand arrow must forward arguments')
