fun leaf() {
    return 1 / 0
}
fun middle() {
    return leaf()
}
fun outer() {
    return middle()
}
outer()
