var file = io.open(io_test_path, 'wb')

fun write_then_fail(output) {
    output.write('closed normally')
    error.raise('write failed')
}

var caught = call(write_then_fail, file)
file.close()
print(caught is error)
print(caught.message)
