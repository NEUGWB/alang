# Native array calls, growth, and indexed reads.
var values = array.create()
var i = 0
while (i < 500000) {
    values.push(i)
    i = i + 1
}

var sum = 0
i = 0
while (i < 500000) {
    sum = sum + values.get(i)
    i = i + 1
}
return sum
