print(false ?? 'fallback')
print('' ?? 'fallback')
print(0 ?? 'fallback')
print(null ?? 'fallback')

var bool_calls = 0
var eq_calls = 0
var object = {
    .name: 'object',
    .__bool: fun(self) { bool_calls += 1; return false },
    .__eq: fun(left, right) { eq_calls += 1; return true },
}
print((object ?? 'fallback').name)
print(bool_calls)
print(eq_calls)

var calls = 0
fun rhs() { calls += 1; return 17 }
print(calls)
print(null ?? rhs())
print(calls)
print(false ?? rhs())
print(calls)
print(null ?? rhs())
print(calls)

print(false ?? false or true)
print(false ?? true ? 1 : 2)
print(true ? null ?? 7 : 8)
print(null ?? null ?? 5)

var left_calls = 0
fun left() { left_calls += 1; return null }
print(left() ?? 9)
print(left_calls)
