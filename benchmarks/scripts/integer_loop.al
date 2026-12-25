# Integer arithmetic and a predictable branch, without function calls.
var sum = 0
var i = 0
while (i < 2000000) {
    if (i % 2 == 0) {
        sum = sum + i
    } else {
        sum = sum - i
    }
    i = i + 1
}
return sum
