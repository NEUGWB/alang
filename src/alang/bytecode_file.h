#pragma once

#include <string_view>

namespace alang {

// Bytecode starts with an invalid UTF-8 byte, so a valid source file cannot
// be mistaken for bytecode regardless of its name or extension.
bool is_bytecode_file(std::string_view filename);

} // namespace alang
