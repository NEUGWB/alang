#include "stdlib/stdlib.h"

#include "stdlib/array.h"
#include "stdlib/bytes.h"

namespace alang {

void register_standard_library(VM& vm) {
    register_array(vm);
    register_bytes(vm);
}

} // namespace alang
