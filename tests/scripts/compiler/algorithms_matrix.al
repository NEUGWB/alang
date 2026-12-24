# 2x3 multiplied by 3x2; the expected result is [[58, 64], [139, 154]].
fun multiply(left, right) {
    var result = array.create()
    for (row in range(left.size())) {
        var result_row = array.create()
        for (column in range(right[0].size())) {
            var sum = 0
            for (inner in range(right.size())) {
                sum = sum + left[row][inner] * right[inner][column]
            }
            result_row.push(sum)
        }
        result.push(result_row)
    }
    return result
}

var left = array.create(array.create(1, 2, 3), array.create(4, 5, 6))
var right = array.create(array.create(7, 8), array.create(9, 10), array.create(11, 12))
var product = multiply(left, right)
print(product[0][0])
print(product[0][1])
print(product[1][0])
print(product[1][1])
