class Iterable {}
Iterable.__iter = 42
var iterable = new Iterable
for (value in iterable) {}
