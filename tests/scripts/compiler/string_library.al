print(string.concat())
print(string.concat('hello', ' ', 'world'))
fun make_letters() {
    var index = 0
    return fun() {
        index = index + 1
        if (index == 1) { return 'a' }
        if (index == 2) { return 'b' }
        if (index == 3) { return 'c' }
    }
}
print(string.join('-', make_letters()))
print(string.join('', fun() {}))
fun make_words() {
    var index = 0
    return fun() {
        index = index + 1
        if (index == 1) { return 'script', index }
        if (index == 2) { return 'iterator', index }
    }
}
print(string.join('/', make_words()))
class Words {}
Words.__iter = fun(self) { return make_words() }
print(string.join(':', new Words))

print(string.format('{0} + {1} = {2}', 1, 2, 3))
print(string.format('{{{1}}} {0}', 'left', 'right'))
print(string.from(null))
print(string.from(true))
print(string.from(42))
print(string.from('same'))

var text = 'banana'
print(text.find('na'))
print(text.find('na', 3))
print(text.find('missing'))
print(text.rfind('na'))
print(text.rfind('na', 3))
print(text.rfind('na', -2))
print(text.replace('na', 'X'))
print(text.replace('na', 'X', 1))
print('ab'.replace('', '-', 2))
print(text.starts_with('ban'))
print(text.starts_with('ana'))
print(text.ends_with('ana'))
print(text.ends_with('ban'))

print(string.concat('[', string.join(', ', '  one   two three  '.split()), ']'))
print(string.concat('[', string.join(', ', 'a,,b,'.split(',')), ']'))
for (word in 'direct iteration'.split()) { print(word) }
print('ABC xyz'.lower())
print('abc XYZ'.upper())
print('  trimmed  '.trim())
print('42'.to_number() + 1)
print('-9_223'.to_number())
print('1_2.5_0'.to_number())
print('not a number'.to_number())
print('9223372036854775808'.to_number())
