var record = {}
print('plain', record.absent, record[2], object.has(record, 'absent'))
record.absent = null
print('present', object.has(record, 'absent'), record.absent)
freeze(record)
print('frozen', call(fun() { return record.other }) is error,
    call(fun() { return record[2] }) is error, record.absent)
unfreeze(record)
print('unfrozen', record.other)

class Base {}
Base.shared = 9
class Child extends Base {}
print('class', Child.shared, Child.unknown)
var instance = new Child
print('instance', instance.missing, instance.shared)
freeze(instance)
print('strict-instance', call(fun() { return instance.missing }) is error)
freeze(Child)
print('strict-class', call(fun() { return Child.unknown }) is error)

var getter = {.__get: fun(self, key) { return 13 }}
freeze(getter)
print('getter', getter.missing)

var nullable = {}
print('coalesce', nullable.missing ?? 5)
nullable.missing = 7
print('coalesce-value', nullable.missing ?? 5)
