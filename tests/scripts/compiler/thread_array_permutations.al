fun generate(values, index) {
    if (index == values.size()) {
        yield values
        return
    }

    var current = index
    while (current < values.size()) {
        fun swap(i, j) {
            var left, right = values.get(i), values.get(j)
            values.set(i, right)
            values.set(j, left)
        }

        swap(index, current)
        generate(values, index + 1)
        swap(current, index)

        current = current + 1
    }
}

fun permutations(values) {
    var worker = thread.create(fun() {
        generate(values, 0)
    })

    return fun() {
        var permutation = worker.run()
        if (worker.state == thread.dead) {
            return
        }
        return permutation
    }
}

for (permutation in permutations(array.create(1, 2, 3))) {
    print(permutation.to_string())
}
