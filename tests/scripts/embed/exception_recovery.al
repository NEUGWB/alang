fun fail(...) {
    var captured, extra = ...
    exception_exports.saved = fun() { return captured, extra }
    host_throw()
}

fun nested(...) {
    return fail(...)
}

var proxy = {
    .__get: fun(self, key) { return fail(42, key) },
    .__set: fun(self, key, value) { fail(value, key) },
    .__add: fun(left, right) { return fail(42, right) },
    .__band: fun(left, right) { return fail(42, right) },
    .__neg: fun(self) { return fail(42) },
    .__eq: fun(left, right) { return fail(42) },
    .__iter: fun(self) { return fail(42) },
    .run: nested,
}

return {
    .nested: nested,
    .proxy: proxy,
    .catch_nested: fun() { return host_catch_nested(nested) },
    .catch_get: fun() { return host_catch_get(proxy) },
    .nested_thread: fun(...) {
        var worker = thread.create(nested)
        return worker.run(...)
    },
}
