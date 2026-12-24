# Knuth-Morris-Pratt, using 0-based string.sub(i, i) characters.
fun kmp(text, pattern) {
    var size = pattern.size()
    if (size == 0) {
        return 0
    }

    var prefix = array.create()
    prefix.resize(size)
    prefix[0] = 0
    var matched = 0
    for (i in range(1, size)) {
        while (matched > 0 and pattern.sub(i, i) != pattern.sub(matched, matched)) {
            matched = prefix[matched - 1]
        }
        if (pattern.sub(i, i) == pattern.sub(matched, matched)) {
            matched = matched + 1
        }
        prefix[i] = matched
    }

    matched = 0
    for (i in range(text.size())) {
        while (matched > 0 and text.sub(i, i) != pattern.sub(matched, matched)) {
            matched = prefix[matched - 1]
        }
        if (text.sub(i, i) == pattern.sub(matched, matched)) {
            matched = matched + 1
        }
        if (matched == size) {
            return i + 1 - size
        }
    }
    return null
}

print(kmp('ababcabcabababd', 'ababd'))
print(kmp('aaaaab', 'aaab'))
print(kmp('abc', 'd'))
print(kmp('abc', ''))
print(kmp('', 'abc'))
print(kmp('ababcabcabababd', 'ababd') == 'ababcabcabababd'.find('ababd'))
