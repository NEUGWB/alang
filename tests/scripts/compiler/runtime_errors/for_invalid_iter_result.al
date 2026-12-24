class Iterable {}
Iterable.__iter = fun(self) { return 42 }
var iterable = new Iterable
for (value in iterable) {}
