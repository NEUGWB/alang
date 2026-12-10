#include "subprocess.h"

#include <array>
#include <cstdio>
#include <stdexcept>
#include <utility>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace alang::test {
namespace {

#ifdef _WIN32
std::string quote_argument(std::string_view argument) {
    std::string result = "\"";
    std::size_t backslashes = 0;
    for (const char character : argument) {
        if (character == '\\') {
            ++backslashes;
            continue;
        }
        if (character == '"') {
            result.append(backslashes * 2 + 1, '\\');
            result.push_back('"');
            backslashes = 0;
            continue;
        }
        result.append(backslashes, '\\');
        backslashes = 0;
        result.push_back(character);
    }
    result.append(backslashes * 2, '\\');
    result.push_back('"');
    return result;
}
#else
std::string quote_argument(std::string_view argument) {
    std::string result = "'";
    for (const char character : argument) {
        if (character == '\'') {
            result += "'\"'\"'";
        } else {
            result.push_back(character);
        }
    }
    result.push_back('\'');
    return result;
}
#endif

int exit_code(int status) {
#ifdef _WIN32
    return status;
#else
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return status;
#endif
}

} // namespace

ProcessResult run_process(const std::filesystem::path& executable, const std::vector<std::string>& arguments,
    bool redirect_stderr) {
#ifdef _WIN32
    // _popen delegates to cmd.exe /c. `call` keeps a quoted executable path
    // intact when the command itself begins with a quote.
    std::string command = "call " + quote_argument(executable.string());
#else
    std::string command = quote_argument(executable.string());
#endif
    for (const std::string& argument : arguments) {
        command.push_back(' ');
        command += quote_argument(argument);
    }
    if (redirect_stderr) {
        command += " 2>&1";
    }

#ifdef _WIN32
    std::FILE* pipe = _popen(command.c_str(), "r");
#else
    std::FILE* pipe = popen(command.c_str(), "r");
#endif
    if (pipe == nullptr) {
        throw std::runtime_error("failed to start subprocess");
    }

    std::string output;
    std::array<char, 4096> buffer{};
    while (std::fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        output += buffer.data();
    }

#ifdef _WIN32
    const int status = _pclose(pipe);
#else
    const int status = pclose(pipe);
#endif
    if (status == -1) {
        throw std::runtime_error("failed to wait for subprocess");
    }
    return {exit_code(status), std::move(output)};
}

} // namespace alang::test
