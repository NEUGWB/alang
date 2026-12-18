#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace alang::test {

struct ProcessResult {
    int exit_code;
    std::string output;
};

ProcessResult run_process(const std::filesystem::path& executable, const std::vector<std::string>& arguments,
    bool redirect_stderr = false);

ProcessResult run_process_with_input(const std::filesystem::path& executable, const std::vector<std::string>& arguments,
    std::string_view input, bool redirect_stderr = false);

} // namespace alang::test
