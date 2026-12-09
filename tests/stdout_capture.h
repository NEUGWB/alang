#pragma once

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace alang::test {

// Captures writes made through the standard C++ stdout stream. This is
// process-global, so output-producing tests that use it must run serially.
class StdoutCapture {
public:
    StdoutCapture()
        : previous_buffer_(std::cout.rdbuf(buffer_.rdbuf())) {}

    StdoutCapture(const StdoutCapture&) = delete;
    StdoutCapture& operator=(const StdoutCapture&) = delete;

    ~StdoutCapture() {
        std::cout.rdbuf(previous_buffer_);
    }

    std::string str() const {
        return buffer_.str();
    }

    std::vector<std::string> lines() const {
        std::vector<std::string> result;
        std::istringstream input(buffer_.str());
        std::string line;
        while (std::getline(input, line)) {
            result.push_back(line);
        }
        return result;
    }

private:
    std::ostringstream buffer_;
    std::streambuf* previous_buffer_;
};

} // namespace alang::test
