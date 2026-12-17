#pragma once

namespace alang {

struct VM;

// Loads every standard-library extension into a VM. A VM should call this
// once, before compiling code that refers to optional library globals.
void load_standard_library(VM& vm);

} // namespace alang
