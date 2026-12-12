// The load one probe client puts on an echo server, on either target: unreliable messages at the engine's tick rate
// and a few reliable ones, with round trips, loss and silences measured.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_net/state_gate.hpp"
#include "retreat_engine_net/transport.hpp"

namespace retreat::engine_net_probe {

struct LoadConfig {
    int seconds = 10;
    int rate = 64;
    std::size_t size = 1100;
    int reliable_rate = 4;
    std::size_t reliable_size = 200;
};

struct ChannelStats {
    std::uint32_t sent = 0;
    std::uint32_t received = 0;
    // Due but not sent because the last one had not left; not counted as sent or lost.
    std::uint32_t skipped = 0;
    std::vector<double> round_trip_ms;

    void merge(const ChannelStats& other);
    // One report line.
    [[nodiscard]] std::string line(const std::string& name) const;
};

class LoadClient {
public:
    LoadClient(const LoadConfig& config, std::unique_ptr<engine_net::ClientTransport> transport)
        : config_(config), transport_(std::move(transport)) {}

    // Sends what is due and takes what arrived. False once the run is over (or the connection ended).
    [[nodiscard]] bool step(double now_ms);
    void close();
    [[nodiscard]] bool connected() const {
        return start_ms_ >= 0.0;
    }
    // -1 while still waiting for a fresh state after a silence, so a run that never recovered does not read as 0.
    [[nodiscard]] double fresh_after_ms() const {
        return silence_ended_ms_ >= 0.0 ? -1.0 : fresh_after_silence_ms;
    }
    [[nodiscard]] double setup_ms() const {
        return setup_ms_;
    }
    // The report lines of this client alone.
    [[nodiscard]] std::vector<std::string> report() const;

    ChannelStats unreliable;
    ChannelStats reliable;
    std::uint32_t stale = 0;
    // After a silence of over a second: how old the oldest state applied was, and how long until a fresh one.
    double longest_silence_ms = 0.0;
    double oldest_applied_after_silence_ms = 0.0;
    double fresh_after_silence_ms = 0.0;
    // Why the connection ended, empty while it has not.
    std::string error;

private:
    void send(engine_net::Channel channel, std::uint32_t sequence, double now_ms, std::size_t size);
    void receive(const engine_net::ClientPacket& packet, double now_ms);
    // Applies the newest state of this step, as the game's client does.
    void apply_newest(double now_ms);

    LoadConfig config_;
    std::unique_ptr<engine_net::ClientTransport> transport_;
    engine_net::NewestTickGate gate_;
    double first_step_ms_ = -1.0;
    double start_ms_ = -1.0;
    double setup_ms_ = 0.0;
    std::uint32_t tick_ = 0;
    std::uint32_t reliable_tick_ = 0;
    double last_receive_ms_ = -1.0;
    double silence_ended_ms_ = -1.0;
    std::uint64_t newest_tick_ = 0;
    double newest_sent_ms_ = -1.0;
};

// The silence line: the same words for one client and for many.
[[nodiscard]] std::string silence_line(std::uint32_t stale, double silence_ms, double applied_age_ms,
                                       double fresh_after_ms);

}  // namespace retreat::engine_net_probe
