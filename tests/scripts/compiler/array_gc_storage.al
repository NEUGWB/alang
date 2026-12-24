var values = array.create('ccc', 'a', 'bb')
values.sort(fun(left, right) {
    gc()
    return left < right
})
print(values.to_string())

values.sort_by(fun(value) {
    gc()
    return value.size()
})
print(values.to_string())

values.insert(1, 'inserted value')
gc()
print(values.remove_at(1))
print(values.to_string())
