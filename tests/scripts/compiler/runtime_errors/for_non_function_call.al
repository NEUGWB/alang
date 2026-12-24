class Iterator {}
Iterator.__call = 42
Iterator.end = null
var iterator = new Iterator
for (value in iterator) {}
