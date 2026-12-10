var result = 0
if (false) {
    result = 1
    print(1 / 0)
}
elseif ('text') {
    result = 2
}
elseif ((1 / 0) > 0) {
    result = 3
}
else {
    result = 4
}
print(result)
if ('') {
    print(1 / 0)
}
else {
    print('else')
}
if (true) {
    if (false) {
        print(1 / 0)
    }
    else {
        print('nested')
    }
}
if (false) {
    print(1 / 0)
}
return result
