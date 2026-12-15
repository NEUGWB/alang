#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <vector>

namespace {

constexpr std::size_t VALUE_COUNT = 4096;
constexpr int ROUNDS = 4096;
constexpr int SAMPLES = 15;

struct MemcpyValue {
    char payload[15];
    std::uint8_t type;

    void set(std::int64_t value) noexcept {
        std::memcpy(payload, &value, sizeof(value));
        type = 1;
    }

    std::int64_t get() const noexcept {
        std::int64_t value;
        std::memcpy(&value, payload, sizeof(value));
        return value;
    }
};

struct DirectValue {
    std::int64_t payload;
    char unused[7];
    std::uint8_t type;

    void set(std::int64_t value) noexcept {
        payload = value;
        type = 1;
    }

    std::int64_t get() const noexcept { return payload; }
};

static_assert(sizeof(MemcpyValue) == 16);
static_assert(sizeof(DirectValue) == 16);

template <typename Value> std::uint64_t run_workload(std::vector<Value>& values) {
    std::uint64_t checksum = 0;
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    for (int round = 0; round < ROUNDS; ++round) {
        seed ^= seed << 7;
        seed ^= seed >> 9;
        for (std::size_t i = 0; i < values.size(); ++i) {
            values[i].set(static_cast<std::int64_t>(seed + i));
        }
        for (std::size_t i = 0; i < values.size(); ++i) {
            checksum += static_cast<std::uint64_t>(values[i].get());
        }
    }
    return checksum;
}

template <typename Value> double measure(std::vector<Value>& values, std::uint64_t& checksum) {
    const auto begin = std::chrono::steady_clock::now();
    checksum += run_workload(values);
    const auto end = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

double median(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

void print_stats(const char* name, const std::vector<double>& samples) {
    const double minimum = *std::min_element(samples.begin(), samples.end());
    const double maximum = *std::max_element(samples.begin(), samples.end());
    const double average = std::accumulate(samples.begin(), samples.end(), 0.0) / samples.size();
    std::printf("%-8s median=%8.3f ms average=%8.3f ms range=%8.3f-%8.3f ms\n", name, median(samples), average, minimum,
        maximum);
}

} // namespace

int main() {
    std::vector<MemcpyValue> memcpy_values(VALUE_COUNT);
    std::vector<DirectValue> direct_values(VALUE_COUNT);
    std::vector<double> memcpy_samples;
    std::vector<double> direct_samples;
    memcpy_samples.reserve(SAMPLES);
    direct_samples.reserve(SAMPLES);
    std::uint64_t checksum = 0;

    for (int sample = 0; sample < SAMPLES; ++sample) {
        if ((sample & 1) == 0) {
            memcpy_samples.push_back(measure(memcpy_values, checksum));
            direct_samples.push_back(measure(direct_values, checksum));
        } else {
            direct_samples.push_back(measure(direct_values, checksum));
            memcpy_samples.push_back(measure(memcpy_values, checksum));
        }
    }

    print_stats("memcpy", memcpy_samples);
    print_stats("direct", direct_samples);
    const double difference = (median(direct_samples) / median(memcpy_samples) - 1.0) * 100.0;
    std::printf("direct relative to memcpy: %+.2f%%\nchecksum=%llu\n", difference,
        static_cast<unsigned long long>(checksum));
    return 0;
}
