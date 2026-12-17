var value = bytes.create(8)
value.write_u8(7, 128)
value.read_u64(0)
