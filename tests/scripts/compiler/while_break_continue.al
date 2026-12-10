var i = 0
var sum = 0
while (i < 6) {
    i = i + 1
    if (i == 2) {
        continue
    }
    if (i == 5) {
        break
    }
    sum = sum + i
}
print(i)
print(sum)
