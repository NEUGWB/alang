fun generate(remaining, prefix) {
    if (remaining.size() == 0) {
        yield prefix
        return
    }

    var index = 0
    while (index < remaining.size()) {
        var rest = ''
        if (index > 0) {
            rest = remaining.sub(0, index - 1)
        }
        if (index + 1 < remaining.size()) {
            rest = string.concat(rest, remaining.sub(index + 1))
        }
        generate(rest, string.concat(prefix, remaining.sub(index, index)))
        index = index + 1
    }
}

var permutations = thread.create(fun() {
    generate('abc', '')
})

while (permutations.state != thread.dead) {
    var value = permutations.run()
    if (permutations.state == thread.suspended) {
        print(value)
    }
}
