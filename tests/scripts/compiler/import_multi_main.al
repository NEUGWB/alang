var first, second, missing = import('import_many.al')
var again_first, again_second = import('./import_many.al')
var scalar = import('import_scalar.al')
var empty = import('import_zero.al')
return first == again_first, second == again_second, missing == null, scalar == 42, empty == null
