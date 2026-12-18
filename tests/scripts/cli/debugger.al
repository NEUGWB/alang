fun outer() {
    var captured = 40
    fun inner(value) {
        value = value + captured
        print(value)
    }
    inner(2)
}
outer()
