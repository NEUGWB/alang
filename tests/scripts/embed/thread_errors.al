fun empty() {}
fun fail() { return 1 / 0 }
fun check(condition) {
    if (!condition) { error.raise('thread error assertion failed') }
}

var ready = thread.create(empty)
check(ready.error() == null)
check(thread.current().error() == null)
ready.run()
check(ready.state == thread.dead)
check(ready.error() == null)

var worker = thread.create(fun() {
    yield 42
    fail()
})
check(worker.error() == null)
check(worker.run() == 42)
check(worker.state == thread.suspended)
check(worker.error() == null)
var protected_result = call(fun() { worker.run() })
check(protected_result == null)
check(worker.state == thread.dead)
var failure = worker.error()
check(failure is error)
check(failure == worker.error())
check(failure.message == 'division by zero')
check(thread.current().error() == null)
check(call(fun() { worker.error(1) }) is error)
check(call(fun() { thread.error(1) }) is error)

var parent = thread.create(fun() {
    var child = thread.create(fail)
    child.run()
    check(thread.current().error() == null)
    return child.error()
})
var nested_error = parent.run()
check(nested_error is error)
check(parent.error() == null)
host_collect()
check(worker.error() == failure)
return worker, failure, nested_error, ready
