var worker = thread.create(fun() {
    yield 'paused'
})
worker.run()
worker.run('unexpected')
