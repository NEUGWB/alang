# Newton iteration compared against the standard math implementation.
fun sqrt_newton(value) {
    var guess = value
    for (i in range(12)) {
        guess = (guess + value / guess) / 2.0
    }
    return guess
}

var root = sqrt_newton(2.0)
print(math.abs(root * root - 2.0) < 1e-12)
print(math.abs(root - math.sqrt(2.0)) < 1e-12)
print(math.abs((0.1 + 0.2) - 0.3) < 1e-15)

# Stay within int64 while checking multiplication beyond double's exact range.
print(3_000_000_000 * 3_000_000_000 == 9_000_000_000_000_000_000)
print(9_000_000_000_000_000_000 // 3_000_000_000 == 3_000_000_000)
