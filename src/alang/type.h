#pragma once

#include <string_view>

namespace alang {

struct VM;

inline constexpr std::string_view TYPE_GLOBAL_NAME = "type";
inline constexpr std::string_view FREEZE_GLOBAL_NAME = "freeze";
inline constexpr std::string_view UNFREEZE_GLOBAL_NAME = "unfreeze";
inline constexpr std::string_view BOOL_TYPE_GLOBAL_NAME = "bool";
inline constexpr std::string_view INT_TYPE_GLOBAL_NAME = "int";
inline constexpr std::string_view FLOAT_TYPE_GLOBAL_NAME = "float";
inline constexpr std::string_view FUNCTION_TYPE_GLOBAL_NAME = "function";
inline constexpr std::string_view C_FUNCTION_TYPE_GLOBAL_NAME = "cfunction";
inline constexpr std::string_view BYTES_TYPE_GLOBAL_NAME = "bytes";
inline constexpr std::string_view CLASS_TYPE_GLOBAL_NAME = "class_t";
inline constexpr std::string_view OBJECT_TYPE_GLOBAL_NAME = "object";
inline constexpr std::string_view NULL_TYPE_NAME = "null_t";
inline constexpr std::string_view INHERITS_FIELD_NAME = "inherits";

void register_types(VM& vm);

} // namespace alang
