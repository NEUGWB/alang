var shortText = 'hello'
print(shortText.size())
print(shortText.sub(1, 3))
print(shortText.sub(-2))
print(shortText.sub(-4, -2))
print(shortText.sub(-100, 100))
print(shortText.sub(3, 1))
print(shortText.sub(100))
print(shortText.sub(0, -100))
print(''.sub(0))
print(shortText)

var longText = '123456789012345'
print(longText.size())
print(longText.sub(1, 13))
print(longText.sub(14))
print(longText)
print('abc'.size())

fun makeSubstring() {
    var captured = '123456789012345'
    fun substring() {
        print(captured.sub(1, 3))
        return captured
    }
    return substring
}
var substring = makeSubstring()
print(substring())
