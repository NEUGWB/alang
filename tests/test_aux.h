#pragma once

#include "alang/compiler.h"

#include <string>
#include <string_view>

namespace alang::test {

std::string read_script(std::string_view filename);

int loadfile(Compiler& compiler, std::string_view filename);

bool dofile(VM& vm, Compiler& compiler, std::string_view filename);

bool dofile(VM& vm, std::string_view filename);

} // namespace alang::test
