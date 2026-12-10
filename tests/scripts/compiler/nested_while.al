var outer = 0
var inner = 0
var count = 0
while (outer < 3) {
    outer = outer + 1
    inner = 0
    while (inner < 4) {
        inner = inner + 1
        if (inner == 2) {
            continue
        }
        if (inner == 3) {
            break
        }
        count = count + 1
    }
    if (outer == 2) {
        continue
    }
    count = count + 10
}
print(outer)
print(count)
