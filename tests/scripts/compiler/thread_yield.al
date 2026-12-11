fun produce(...) {
    yield thread.current().state, ...
    yield 'fixed', 7
    yield
    return 'done', 9
}

var worker = thread.create(produce)
print(worker.state)

var running, first, second = worker.run('first', 'second')
print(running)
print(first)
print(second)
print(worker.state)

var fixed, fixed_number = worker.run()
print(fixed)
print(fixed_number)
print(worker.state)

var empty = worker.run()
print(empty)
print(worker.state)

var final, number = worker.run()
print(final)
print(number)
print(worker.state)

var captured = thread.create(fun() {
    var text = 'before'
    var read = fun() { return text }
    yield read()
    text = 'after'
    return read()
})
print(captured.run())
print(captured.run())
