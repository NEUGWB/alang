fun fresh() {
    var value = {.value: 42, .text: 'a long string kept by a returned closure'}
    value.self = value
    value.callback = fun() { return value.text }
    force_result_gc()
    return value
}

class ResultProxy {
    fun make(self) { return fresh() }
}
ResultProxy.__get = fun(self, key) { return fresh() }
ResultProxy.__add = fun(left, right) { return fresh() }
ResultProxy.__band = fun(left, right) { return fresh() }
ResultProxy.__neg = fun(value) { return fresh() }
ResultProxy.__eq = fun(left, right) { return fresh() }
ResultProxy.__set = fun(self, key, value) { force_result_gc() }

class ResultIterable {}
ResultIterable.__iter = fun(self) {
    var first = true
    var iterator = fun() {
        if (first) {
            first = false
            return fresh()
        }
        return
    }
    force_result_gc()
    return iterator
}

fun worker() {
    yield fresh()
    return fresh()
}

fun multiple() {
    var value = fresh()
    var callback = value.callback
    force_result_gc()
    return null, 42, 1.5, true, 'short', value, value, callback
}

fun fail() { return 1 / 0 }

fun error_value() {
    var value = call(fail)
    force_result_gc()
    return value
}

return {.fresh: fresh, .multiple: multiple, .proxy: new ResultProxy, .iterable: new ResultIterable, .worker: worker, .fail: fail, .error_value: error_value}
