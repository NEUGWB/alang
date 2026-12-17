#include "stdlib/stdlib.h"

#include "stdlib/array.h"

namespace alang {

void load_standard_library(VM& vm) { register_array(vm); }

} // namespace alang
