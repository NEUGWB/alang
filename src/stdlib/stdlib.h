#pragma once

namespace alang {

struct VM;

// Registers every standard-library extension with a VM. A VM should call this
// once, before compiling code that refers to optional library globals.
void register_standard_library(VM& vm);

} // namespace alang
