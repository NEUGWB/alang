fun open_and_forget(path) {
    var file = io.open(path, 'wb')
    file.write('GC')
}

open_and_forget(io_test_path)
