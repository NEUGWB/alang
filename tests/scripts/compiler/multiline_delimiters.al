fun apply(f, x) {
    return f(x)
}

var data =
    {0: 40}
var result = apply(
    fun(value) {
        var offset =
            1
        return value +
            offset
    },
    (
        data[
            0 # key on its own line
        ] + 1
    )
)

if (
    result == 42
) {
    print(result)
}

return result
