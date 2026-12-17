#include "stdlib/stdlib.h"

#include "stdlib/array.h"
#include "stdlib/bytes.h"
#include "stdlib/io.h"
#include "stdlib/math.h"

namespace alang {

void register_standard_library(VM& vm) {
    register_array(vm);
    register_bytes(vm);
    register_io(vm);
    register_math(vm);
}

} // namespace alang
