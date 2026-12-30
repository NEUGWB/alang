fun expect(condition) {
    if (!condition) {
        error.raise('literal assertion failed')
    }
}

# Radix prefixes affect the spelling, not the runtime type or integer precision.
expect(0x2A == 0o52 and 0o52 == 0b10_1010)
expect(0X2a is int and 0O52 is int and 0B101010 is int)
expect(0123 == 123)
expect(0x20_0000_0000_0001 == 9_007_199_254_740_993)
expect(0x7fff_ffff_ffff_ffff == 9_223_372_036_854_775_807)
expect(0o777777777777777777777 == 0x7fff_ffff_ffff_ffff)
expect(-0x2a + 0o52 * 0b10 == 42)
expect((0b1010 & 0xC) == 0o10)

# Scientific notation always produces Float, including integral and zero values.
expect(1e0 is float and 0E0 is float)
expect(1e3 == 1000.0 and 2E+2 == 200.0 and 2e-2 == 0.02)
expect(1_2.5_0e-0_1 == 1.25)
expect(-1e-2 * 1e2 == -1.0)

# Escapes are decoded once; embedded NUL bytes retain their position and length.
expect('it\'s' == 'it\x27s')
expect('\"' == '"')
expect('C:\\logs\\'.size() == 8)
expect('\a\b\f\n\r\t\v' == '\x07\x08\x0c\x0A\x0d\x09\x0b')
expect('\x4142' == 'A42')
expect('\01' == string.concat('\x00', '1'))
expect('a\0b'.size() == 3)
expect('a\0b'.sub(1, 1) == '\x00')
expect('\x80\xFf'.size() == 2)
expect('\\n'.size() == 2)

# Triple quotes keep actual source newlines and use the same escape rules.
expect('''line one
line two''' == 'line one\nline two')
expect('''a'b''c''' == 'a\'b\'\'c')
expect('''line\nend''' == 'line\nend')

var fields = {'a\nb': 7, 'x\0y': 11, 0x2A: 'hex'}
expect(fields['a\x0Ab'] == 7)
expect(fields['x\x00y'] == 11)
expect(fields[0b101010] == 'hex')

# Both short and long decoded strings reach the VM through the same literal path.
print('line one\nline two')
print('literals ok')
return 'a\0b\xff', 'a long string with\0embedded NUL', 0x20_0000_0000_0001, 1.25e-1
