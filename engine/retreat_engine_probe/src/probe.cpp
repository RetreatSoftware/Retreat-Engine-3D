#include "retreat_engine_probe/probe.hpp"

#include <bit>
#include <cmath>

namespace retreat::engine_probe {

std::expected<float, ProbeError> mean(std::span<const float> values) {
    if (values.empty()) {
        return std::unexpected(ProbeError::EmptyInput);
    }
    float sum = 0.0F;
    for (const float value : values) {
        sum += value;
    }
    return sum / static_cast<float>(values.size());
}

std::uint64_t float_fingerprint(std::uint32_t steps) {
    constexpr std::uint64_t fnv_offset = 0xcbf29ce484222325ULL;
    constexpr std::uint64_t fnv_prime = 0x00000100000001b3ULL;
    std::uint64_t hash = fnv_offset;
    float value = 1.0F;
    for (std::uint32_t step = 1; step <= steps; ++step) {
        const auto n = static_cast<float>(step);
        value = std::sqrt(value * n + 1.0F) - value / (n + 3.0F);
        const auto truncated = static_cast<std::int32_t>(value * 1000.0F);
        value += static_cast<float>(truncated % 7) * 0.125F;
        hash = (hash ^ std::bit_cast<std::uint32_t>(value)) * fnv_prime;
    }
    return hash;
}

const char* probe_name() {
    return "retreat_engine_probe";
}

}  // namespace retreat::engine_probe
