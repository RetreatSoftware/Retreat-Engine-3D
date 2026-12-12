// What one-shot effects need to know about networking. The net tasks (N1+) write these; without a network they stay
// as they are, so every effect is due at once.
#pragma once

#include <cstdint>
#include <optional>

namespace retreat::engine_api {

// The server tick this client currently draws other players at; empty on a server and in single player.
struct NetViewTick {
    std::optional<double> view;
};

// The server tick being simulated, as a client numbers it (the Rust `NetClient.tick + 1`); 0 without a client. Not
// FixedTime::tick(): a client runs ahead of the server and jumps.
struct NetSimulatedTick {
    std::uint64_t tick = 0;
};

}  // namespace retreat::engine_api
