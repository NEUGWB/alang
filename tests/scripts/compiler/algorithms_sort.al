# Insertion sort uses array indexing; the library sort is an independent path.
fun insertion_sort(source) {
    var result = array.from(source)
    for (i in range(1, result.size())) {
        var value = result[i]
        var j = i
        while (j > 0 and result[j - 1] > value) {
            result[j] = result[j - 1]
            j = j - 1
        }
        result[j] = value
    }
    return result
}

var original = array.create(9, -1, 9, 3, 0, -5, 2, 3)
var manual = insertion_sort(original)
var builtin = array.from(original)
builtin.sort()
print(manual.to_string())
print(builtin == manual)
print(original.to_string())
