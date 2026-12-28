var n = 10
var f = 1.5
var score = 0

if (n == 10) { score = score + 1 }
if (n != 9) { score = score + 1 }
if (n < 11) { score = score + 1 }
if (n <= 10) { score = score + 1 }
if (n > 9) { score = score + 1 }
if (n >= 10) { score = score + 1 }

if (n + 2 == 12 and !(n < 5 or n > 20)) {
    score = score + 1
}
if (true or 1 / 0 == 0) { score = score + 1 }
if (false and 1 / 0 == 0) { score = score + 100 }

var other = 10
if (n == other) { score = score + 1 }
var changing = 1
fun change() {
    changing = 2
    return 1
}
if (changing == change()) { score = score + 1 }

var i = 0
while (i < 3 and !(i == 2)) {
    i = i + 1
}

return score, i, n + 2, n - 2, n * 2, n / 4, n // 4, n % 4,
    n & 3, n | 3, n ~ 3, n << 1, n >> 1,
    n == 10, n != 10, n < 10, n <= 10, n > 10, n >= 10,
    f + 2, n + 256, n + -1
