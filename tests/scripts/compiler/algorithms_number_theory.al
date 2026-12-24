# Euclid's algorithm also exercises simultaneous assignment with overlapping names.
fun gcd(a, b) {
    while (b != 0) {
        a, b = b, a % b
    }
    return a
}

print(gcd(270, 192))
print(gcd(391, 299))
print(gcd(0, 37))

# Eratosthenes: there are 168 primes up to 1000, whose sum is 76127.
var composite = array.create()
composite.resize(1001)
var count = 0
var sum = 0
for (candidate in range(2, 1001)) {
    if (composite[candidate] == null) {
        count = count + 1
        sum = sum + candidate
        if (candidate * candidate <= 1000) {
            var multiple = candidate * candidate
            while (multiple <= 1000) {
                composite[multiple] = true
                multiple = multiple + candidate
            }
        }
    }
}
print(count)
print(sum)

# Adjacent integers above 2^53 must not be rounded through double.
print(9_007_199_254_740_993 - 9_007_199_254_740_992)
