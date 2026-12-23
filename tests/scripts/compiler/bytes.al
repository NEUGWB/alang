var data = bytes.create(24, bytes.little_endian)
var big = bytes.create(24, bytes.big_endian)
print(data.size())
print(data is bytes)
print(bytes.native_endian == bytes.little_endian or bytes.native_endian == bytes.big_endian)
print(data.endian() == bytes.little_endian)
print(big.endian() == bytes.big_endian)

data.write_i8(0, -128)
data.write_u8(1, 255)
data.write_i16(2, -12345)
data.write_i32(4, -123456789)
data.write_i64(8, -5000000000)
data.write_f32(16, 1.5)
data.write_u16(20, 4660)

big.write_u16(0, 54321)
big.write_u32(2, 4000000000)
big.write_i64(6, 5000000000)
big.write_f64(14, -2.25)
big.write_u16(22, 4660)

print(data.read_i8(0))
print(data.read_u8(1))
print(data.read_i16(2))
print(big.read_u16(0))
print(data.read_i32(4))
print(big.read_u32(2))
print(data.read_i64(8))
print(big.read_i64(6))
print(data.read_f32(16))
print(big.read_f64(14))
print(data.read_u8(20))
print(data.read_u8(21))
print(big.read_u8(22))
print(big.read_u8(23))

data.resize(26)
print(data.size())
print(data.read_u16(24))

var text = bytes.from_string('ABC', bytes.big_endian)
print(text.size())
print(text.to_string())
print(text.read_u8(0))
print(text.read_u8(1))
print(text.read_u8(2))
print(text.read_u16(0))
text.clear()
print(text.size())

var prefixed_hex = bytes.from_hex('0x00aF10', bytes.big_endian)
print(prefixed_hex.size())
print(prefixed_hex.read_u8(0))
print(prefixed_hex.read_u8(1))
print(prefixed_hex.read_u8(2))
print(prefixed_hex.read_u16(1))

var upper_prefixed_hex = bytes.from_hex('0Xff')
print(upper_prefixed_hex.read_u8(0))

var plain_hex = bytes.from_hex('1234')
print(plain_hex.read_u8(0))
print(plain_hex.read_u8(1))
if (bytes.native_endian == bytes.little_endian) {
    print(plain_hex.read_u16(0) == 13330)
} else {
    print(plain_hex.read_u16(0) == 4660)
}

var native_data = bytes.create(2)
print(native_data.endian() == bytes.native_endian)
native_data.write_u16(0, 4660)
if (bytes.native_endian == bytes.little_endian) {
    print(native_data.read_u8(0) == 52 and native_data.read_u8(1) == 18)
} else {
    print(native_data.read_u8(0) == 18 and native_data.read_u8(1) == 52)
}
