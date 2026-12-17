var value = freeze({
    .__set: fun(self, name, assigned) { self.called = true },
})
value.field = 1
