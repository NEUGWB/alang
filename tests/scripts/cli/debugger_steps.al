fun leaf(value) {
    var doubled = value * 2
    return doubled
}
fun middle(value) {
    var result = leaf(value)
    result = result + 1
    return result
}
var answer = middle(20)
print(answer)
