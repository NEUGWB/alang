class Callable {}
Callable.__call = fun(self) {
    return 1
}

var value = new Callable
value.__call = 42
return value()
