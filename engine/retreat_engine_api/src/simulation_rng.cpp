#include "retreat_engine_api/simulation_rng.hpp"

namespace retreat::engine_api {

namespace {

constexpr std::uint64_t fnv_offset_basis = 0xcbf29ce484222325ULL;
constexpr std::uint64_t fnv_prime = 0x00000100000001b3ULL;

void mix_byte(std::uint64_t& hash, std::uint8_t byte) {
    hash ^= byte;
    hash *= fnv_prime;
}

// Eight bytes, least significant first: the same on every platform, whatever its endianness.
void mix_u64_little_endian(std::uint64_t& hash, std::uint64_t value) {
    for (unsigned shift = 0; shift < 64U; shift += 8U) {
        mix_byte(hash, static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
}

void mix_text(std::uint64_t& hash, std::string_view text) {
    for (const char character : text) {
        mix_byte(hash, static_cast<std::uint8_t>(character));
    }
}

}  // namespace

coresdk_rng::RetreatRng SimulationSeed::stream(std::string_view stream_id, std::string_view key) const {
    std::uint64_t hash = fnv_offset_basis;
    mix_u64_little_endian(hash, value);
    mix_u64_little_endian(hash, static_cast<std::uint64_t>(stream_id.size()));
    mix_text(hash, stream_id);
    mix_text(hash, key);
    return coresdk_rng::RetreatRng::from_seed(hash);
}

}  // namespace retreat::engine_api
