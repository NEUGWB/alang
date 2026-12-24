var total = 0
for (item in range(6)) {
    if (item == 1) {
        continue
    }
    if (item == 4) {
        break
    }
    total = total + item
}
return total
