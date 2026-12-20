// An in-process game session (port of net/harness.rs): one server and N clients, each a full App, joined by a
// LoopbackNetwork with latency, jitter and loss. step() advances every machine by one tick, so a test is fast,
// reproducible and needs no real network; run_frames() runs the clients as real apps run (rendered frames over
// their own fixed loop). The server and clients are the real ones. A module's tests may use it.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_core/app_runner.hpp"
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
    // How long a client keeps trying to reconnect (the production default; a test may shorten it).
    std::uint64_t reconnect_window_ticks = ClientConfig{}.reconnect_window_ticks;
};

// Adds the game to one machine's app (resources, systems, commands); called for the server and for each client
// before the networking is installed.
using HarnessGame = void (*)(engine_api::App&);

// How a client's clock advances against the server's in step(): a frame every `every_ticks` server ticks that
// simulates the time passed (times `speed`), at most `max_ticks_per_frame` ticks; the rest is lost.
struct ClientFrames {
    std::uint64_t every_ticks = 1;
    std::uint64_t max_ticks_per_frame = 16;
    double speed = 1.0;  // 1 keeps the server's rate; 0.9 is a clock that runs slow
};

class NetHarness {
public:
    NetHarness(const HarnessConfig& config, std::uint32_t client_count, HarnessGame game);

    // One tick of the network and of every machine.
    void step();
    void run(std::uint64_t ticks);
    // Changes how fast client `index` runs in step() from now on.
    void set_client_frames(std::size_t index, const ClientFrames& frames) {
        clocks_.at(index).frames = frames;
    }
    // `frames` rendered frames of `frame_ns` real time each: every client runs AppRunner::update (fixed loop,
    // per-frame systems, drawing between ticks) while the server ticks at its own rate. `after_frame` is called
    // after every frame. Do not mix with step() afterwards.
    template <class AfterFrame>
    void run_frames(engine_api::DurationNs frame_ns, std::uint64_t frames, AfterFrame after_frame) {
        for (std::uint64_t index = 0; index < frames; ++index) {
            run_frame(frame_ns);
            after_frame(index);
        }
    }
    // In run_frames: a frozen client draws no frames (a dragged or suspended window); when thawed, its next frame
    // sees all the time that passed.
    void set_client_frozen(std::size_t index, bool frozen) {
        clocks_.at(index).frozen = frozen;
    }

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
    struct ClientClock {
        ClientFrames frames;
        double owed_ticks = 0.0;
        bool frozen = false;
        engine_api::DurationNs owed_ns = 0;  // in run_frames: time not drawn yet
    };

    [[nodiscard]] std::unique_ptr<engine_api::App> make_machine(HarnessGame game) const;
    void run_frame(engine_api::DurationNs frame_ns);
    void tick_server();

    std::shared_ptr<engine_net::LoopbackNetwork> network_;
    std::unique_ptr<engine_api::App> server_app_;
    std::vector<std::unique_ptr<engine_api::App>> client_apps_;
    std::vector<std::unique_ptr<engine_core::AppRunner>> runners_;  // one per client, over its app
    std::vector<ClientClock> clocks_;
    engine_api::DurationNs owed_server_ns_ = 0;
    std::uint64_t tick_ = 0;
};

}  // namespace retreat::engine_netcore
