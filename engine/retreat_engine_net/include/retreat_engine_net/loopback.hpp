// An in-process network for tests and the harness: any number of clients connect to one server over simulated
// links (simulated_link.hpp), timed in fixed ticks. Port of the Rust `LoopbackNetwork`.
#pragma once

#include <cstdint>
#include <memory>

#include "retreat_engine_net/simulated_link.hpp"
#include "retreat_engine_net/transport.hpp"

namespace retreat::engine_net {

struct LoopbackState;  // src/loopback.cpp

// The owner calls `set_tick` once per tick; latency is counted in those ticks. The server and client ends share
// the network's state, so they may outlive the LoopbackNetwork object.
class LoopbackNetwork {
public:
    LoopbackNetwork(LinkConditions up, LinkConditions down, std::uint64_t seed);

    // Messages sent from now are due `latency_ticks` after this tick.
    void set_tick(std::uint64_t tick);
    // The server's end (one per network).
    [[nodiscard]] std::unique_ptr<ServerTransport> server();
    // A new client; its connection id is its index in connection order.
    [[nodiscard]] std::unique_ptr<ClientTransport> connect();
    // Ends a connection as a network failure: both ends hear it once.
    void disconnect(ConnectionId id);
    // For messages sent from now on, on every connection, later ones included.
    void set_conditions(LinkConditions up, LinkConditions down);
    // An outage: while down nothing arrives, the ends report a backlog, and the queued messages arrive late
    // afterwards.
    void set_down(bool down);

private:
    std::shared_ptr<LoopbackState> state_;
};

}  // namespace retreat::engine_net
