var first = import('import_exports.al')
var second = import('./import_exports.al')
var nested = import('import_nested/parent.al')
return first == second, first == nested.shared, first.next(), second.next()
