class Dynamic {}
Dynamic.__get = 1
var value = new Dynamic
print(value.missing)
