fun fib_recursive(n) {
    if (n < 2) {
        return n
    }
    return fib_recursive(n - 1) + fib_recursive(n - 2)
}

fun fib_iterative(n) {
    var previous = 0
    var current = 1
    for (i in range(n)) {
        previous, current = current, previous + current
    }
    return previous
}

var same = true
for (n in range(21)) {
    if (fib_recursive(n) != fib_iterative(n)) {
        same = false
    }
}
print(same)
print(fib_recursive(10))
print(fib_iterative(20))

# Backtracking through a nested recursive closure: four subsets sum to 7.
fun subset_count(values, target) {
    fun visit(index, total) {
        if (index == values.size()) {
            if (total == target) {
                return 1
            }
            return 0
        }
        return visit(index + 1, total) + visit(index + 1, total + values[index])
    }
    return visit(0, 0)
}
print(subset_count(array.create(1, 2, 3, 4, 5, 6), 7))
