// An in-process game session (port of net/harness.rs): one server and N clients, each a full App, joined by a
// LoopbackNetwork with latency, jitter and loss. step() advances every machine by one tick, so a test is fast,
// reproducible and needs no real network. The server and clients are the real ones. A module's tests may use it.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_net/loopback.hpp"
#include "retreat_engine_netcore/client.hpp"
#include "retreat_engine_netcore/server.hpp"

namespace retreat::engine_netcore {

struct HarnessConfig {
    // Ticks clients add to the measured round trip; it must cover jitter plus one tick (negative: inputs are late).
    std::int64_t margin_ticks = 2;
    std::uint64_t state_interval_ticks = 2;
    std::size_t send_budget_bytes = default_send_budget_bytes;
    engine_net::LinkConditions up;    // client to server
    engine_net::LinkConditions down;  // server to client
    std::uint64_t seed = 1;
    ServerLimits limits;
    std::vector<std::string> allowed_commands;
};

// Adds the game to one machine's app (resources, systems, commands); called for the server and for each client
// before the networking is installed.
using HarnessGame = void (*)(engine_api::App&);

class NetHarness {
public:
    NetHarness(const HarnessConfig& config, std::uint32_t client_count, HarnessGame game);

    // One tick of the network and of every machine.
    void step();
    void run(std::uint64_t ticks);

    [[nodiscard]] engine_api::App& server_app() {
        return *server_app_;
    }
    [[nodiscard]] engine_api::App& client_app(std::size_t index) {
        return *client_apps_.at(index);
    }
    [[nodiscard]] NetServer& server();
    [[nodiscard]] NetClient& client(std::size_t index);
    [[nodiscard]] engine_net::LoopbackNetwork& network() {
        return *network_;
    }
    [[nodiscard]] bool all_joined();
    // Runs until every client joined; false after `limit` ticks.
    [[nodiscard]] bool run_until_joined(std::uint64_t limit);

private:
    [[nodiscard]] std::unique_ptr<engine_api::App> make_machine(HarnessGame game) const;

    std::shared_ptr<engine_net::LoopbackNetwork> network_;
    std::unique_ptr<engine_api::App> server_app_;
    std::vector<std::unique_ptr<engine_api::App>> client_apps_;
    std::uint64_t tick_ = 0;
};

}  // namespace retreat::engine_netcore
