// The seeded random-number source for everything a command script can observe.
#pragma once

#include <cstdint>
#include <string_view>

#include "retreat_coresdk_rng/rng.hpp"

namespace retreat::engine_api {

// The one shared RNG for simulation (spawn positions, AI choices...). Seeded from the `--seed` launch argument, so a
// command script gives the same result on every run and on every platform. Do not create other RNGs for anything
// that changes game state, except the derived streams of SimulationSeed::stream: other numbers are not
// reproducible. A resource, so a snapshot (rollback) copies it with the rest of the world.
struct SimulationRng {
    coresdk_rng::RetreatRng rng = coresdk_rng::RetreatRng::from_seed(0);

    [[nodiscard]] static SimulationRng from_seed(std::uint64_t seed) {
        return SimulationRng{.rng = coresdk_rng::RetreatRng::from_seed(seed)};
    }
    [[nodiscard]] bool operator==(const SimulationRng&) const = default;
};

// The seed the simulation started from (`--seed`), for DERIVED STREAMS: a roll that must not depend on how many
// numbers other systems drew from the shared SimulationRng before it (a monster's drop must not move when an
// extraction portal rolled once more on a slow machine) takes its own stream, named by a fixed `stream` id and a
// `key` that names the one event. The same seed, stream and key give the same numbers on every machine and run.
struct SimulationSeed {
    std::uint64_t value = 0;

    // Pure: FNV-1a 64 over the seed (8 bytes, little endian), the stream's length (8 bytes, little endian), the
    // stream's bytes and the key's bytes, as the number the stream's RNG is seeded with. The length keeps a stream
    // id from colliding with a key that contains it. Reproduces the Rust `SimulationSeed::stream` bit for bit
    // (migration/reference/values/derived_streams.json).
    [[nodiscard]] coresdk_rng::RetreatRng stream(std::string_view stream_id, std::string_view key) const;

    [[nodiscard]] bool operator==(const SimulationSeed&) const = default;
};

}  // namespace retreat::engine_api
