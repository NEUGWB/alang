class Printer {
    fun echo(self, value) { return 'bytecode' }
}
var printer = new Printer
printer.echo = nativeEcho
print(printer.echo('native'))
