class Bits {}
Bits.create = fun(value) {
    var bits = new Bits
    bits.value = value
    return bits
}
Bits.__band = fun(left, right) {
    return Bits.create(left.value & right.value)
}
Bits.__bor = fun(left, right) {
    return Bits.create(left.value | right.value)
}
Bits.__bxor = fun(left, right) {
    return Bits.create(left.value ~ right.value)
}
Bits.__shl = fun(left, count) {
    return Bits.create(left.value << count)
}
Bits.__shr = fun(left, count) {
    return Bits.create(left.value >> count)
}
Bits.__pos = fun(operand) {
    return Bits.create(+operand.value)
}
Bits.__neg = fun(operand) {
    return Bits.create(-operand.value)
}
Bits.__bnot = fun(operand) {
    return Bits.create(~operand.value)
}
Bits.__not = fun(operand) {
    return operand.value == 0
}

var left = Bits.create(12)
var right = Bits.create(10)
print((left & right).value)
print((left | right).value)
print((left ~ right).value)
print((left << 2).value)
print((left >> 2).value)
print((+left).value)
print((-left).value)
print((~left).value)
print(!left)
print(!Bits.create(0))
