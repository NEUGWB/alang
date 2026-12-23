var max = 9_223_372_036_854_775_807
var min = -max - 1

return int.from(42) == 42,
       type(int.from(42)) == int,
       int.from(1.99) == 1,
       int.from(-1.99) == -1,
       int.from(-9_223_372_036_854_775_808.0) == min,
       int.from(max) == max,
       int.from('  -42') == -42,
       float.from(42) == 42.0,
       float.from(1.5) == 1.5,
       float.from('1.25') == 1.25,
       type(float.from(42)) == float,
       float.from(max) == 9_223_372_036_854_775_808.0
