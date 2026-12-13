fun add(left, right) {
    return left + right
}

fun pair(first, second) {
    return first, second
}

fun host_method(self, value) {
    return self.start + value
}

fun fail() {
    return 1 / 0
}

class EmbeddedCounter {
    fun increase_by_value(self, value) {
        return self.start + value + very_long_global_name
    }
}

return add, pair, host_method, fail, EmbeddedCounter
