var value = {.number: 1}
print(freeze(value) == value)
print(unfreeze(value) == value)
value.number = 2
value.added = 3
print(value.number)
print(value.added)

class Holder {}
print(freeze(Holder) == Holder)
print(unfreeze(Holder) == Holder)
Holder.answer = 42
print(Holder.answer)

return freeze({.name: 'result'})
