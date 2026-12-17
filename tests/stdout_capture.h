#pragma once

#include "alang/vm.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace alang::test {

// Captures a VM's C stdout stream in a standard C temporary file. The VM
// does not own either stream; this guard restores the previous FILE first.
class StdoutCapture {
public:
    explicit StdoutCapture(VM& vm) : vm(vm), previous(vm.output()), file(std::tmpfile()) {
        if (file == nullptr) {
            throw std::runtime_error("cannot create stdout capture file");
        }
        vm.set_output(file);
    }

    StdoutCapture(const StdoutCapture&) = delete;
    StdoutCapture& operator=(const StdoutCapture&) = delete;

    ~StdoutCapture() {
        vm.set_output(previous);
        std::fclose(file);
    }

    std::string str() {
        if (std::fflush(file) != 0) {
            throw std::runtime_error("cannot flush stdout capture file");
        }
        const long end = std::ftell(file);
        if (end < 0 || std::fseek(file, 0, SEEK_SET) != 0) {
            throw std::runtime_error("cannot seek stdout capture file");
        }

        std::string result(static_cast<std::size_t>(end), '\0');
        if (!result.empty() && std::fread(&result[0], 1, result.size(), file) != result.size()) {
            throw std::runtime_error("cannot read stdout capture file");
        }
        if (std::fseek(file, 0, SEEK_END) != 0) {
            throw std::runtime_error("cannot restore stdout capture position");
        }
        return result;
    }

    std::vector<std::string> lines() {
        const std::string output = str();
        std::vector<std::string> result;
        std::size_t first = 0;
        while (first < output.size()) {
            const std::size_t newline = output.find('\n', first);
            const std::size_t last = newline == std::string::npos ? output.size() : newline;
            std::size_t length = last - first;
            if (length != 0 && output[first + length - 1] == '\r') {
                --length;
            }
            result.emplace_back(output.data() + first, length);
            if (newline == std::string::npos) {
                break;
            }
            first = newline + 1;
        }
        return result;
    }

private:
    VM& vm;
    std::FILE* previous;
    std::FILE* file;
};

} // namespace alang::test
