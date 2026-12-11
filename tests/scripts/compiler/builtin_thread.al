fun calculate(left, right) {
    return left + right, left - right
}

var main = thread.current()
print(main)
print(main == thread.current())
print(main.state)

print(thread.ready)
print(thread.running)
print(thread.suspended)
print(thread.dead)

var worker = thread.create(calculate)
print(worker)
print(worker.state)
var sum, difference = worker.run(20, 8)
print(sum)
print(difference)
print(worker.state)

fun execute(value) {
    var caller = thread.current()
    var nested = thread.create(fun(extra) {
        return value + extra, value
    })
    var changed, original = nested.run(2)
    return changed, original, thread.current() == caller
}

var captured, original, restored = execute(40)
print(captured)
print(original)
print(restored)

var native = thread.create(print)
native.run('from worker')

var observed = null
observed = thread.create(fun() {
    return thread.current() == observed, thread.current().state
})
var is_current, current_state = observed.run()
print(is_current)
print(current_state)
print(thread.current() == main)
