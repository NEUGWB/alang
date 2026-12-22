#include "stdlib/stdlib.h"

#include "stdlib/array.h"
#include "stdlib/bytes.h"
#include "stdlib/io.h"
#include "stdlib/math.h"
#include "stdlib/os.h"
#include "stdlib/range.h"
#include "stdlib/time.h"

namespace alang {

void register_standard_library(VM& vm) {
    register_array(vm);
    register_bytes(vm);
    register_io(vm);
    register_math(vm);
    register_os(vm);
    register_range(vm);
    register_time(vm);
}

} // namespace alang
