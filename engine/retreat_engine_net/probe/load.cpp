#include "load.hpp"

#include <algorithm>
#include <format>
#include <variant>

#include "retreat_engine_net/wire.hpp"

namespace retreat::engine_net_probe {

namespace {

// Past the end of the run, so the last echoes and retransmissions arrive.
constexpr double drain_ms = 3000.0;
constexpr double connect_limit_ms = 20'000.0;

double percentile(const std::vector<double>& sorted, double fraction) {
    if (sorted.empty()) {
        return -1.0;
    }
    return sorted[static_cast<std::size_t>(fraction * static_cast<double>(sorted.size() - 1))];
}

// The echo payload: a wire header, the sequence number and the send time, padded.
std::vector<std::uint8_t> make_payload(std::uint32_t sequence, double sent_ms, std::size_t size) {
    engine_net::ByteWriter writer;
    engine_net::write_header(writer);
    writer.write_u32(sequence);
    writer.write_u64(static_cast<std::uint64_t>(sent_ms * 1000.0));
    std::vector<std::uint8_t> bytes = writer.take();
    bytes.resize(std::max(bytes.size(), size), 0);
    return bytes;
}

}  // namespace

void ChannelStats::merge(const ChannelStats& other) {
    sent += other.sent;
    received += other.received;
    skipped += other.skipped;
    round_trip_ms.insert(round_trip_ms.end(), other.round_trip_ms.begin(), other.round_trip_ms.end());
}

std::string ChannelStats::line(const std::string& name) const {
    std::vector<double> sorted = round_trip_ms;
    std::ranges::stable_sort(sorted);
    const double lost = sent > 0 ? 100.0 * (static_cast<double>(sent) - received) / sent : 0.0;
    return std::format(
        "{} sent={} received={} lost={:.2f}% skipped={} rtt_ms p50={:.1f} p95={:.1f} p99={:.1f} max={:.1f}", name, sent,
        received, lost, skipped, percentile(sorted, 0.5), percentile(sorted, 0.95), percentile(sorted, 0.99),
        percentile(sorted, 1.0));
}

std::string silence_line(std::uint32_t stale, double silence_ms, double applied_age_ms, double fresh_after_ms) {
    return std::format("stale={} silence_ms={:.0f} applied_age_ms={:.0f} fresh_after_ms={:.0f}", stale, silence_ms,
                       applied_age_ms, fresh_after_ms);
}

std::vector<std::string> LoadClient::report() const {
    std::vector<std::string> lines{
        std::format("connected {} of 1 client(s); setup_ms max={:.0f}", connected() ? 1 : 0, setup_ms_),
        unreliable.line("unreliable"), reliable.line("reliable"),
        silence_line(stale, longest_silence_ms, oldest_applied_after_silence_ms, fresh_after_ms())};
    if (!error.empty()) {
        lines.push_back("error: " + error);
    }
    return lines;
}

void LoadClient::send(engine_net::Channel channel, std::uint32_t sequence, double now_ms, std::size_t size) {
    ChannelStats& stats = channel == engine_net::Channel::Unreliable ? unreliable : reliable;
    // Skipped when the last one has not left, as the game does.
    if (channel == engine_net::Channel::Unreliable && transport_->unreliable_backlogged()) {
        ++stats.skipped;
        return;
    }
    ++stats.sent;
    transport_->send(channel, make_payload(sequence, now_ms, size));
}

void LoadClient::receive(const engine_net::ClientPacket& packet, double now_ms) {
    engine_net::ByteReader reader(packet.bytes);
    retreat::engine_net::read_header(reader);
    const std::uint32_t sequence = reader.read_u32("sequence");
    const double sent_ms = static_cast<double>(reader.read_u64("sent_us")) / 1000.0;
    if (!reader.ok()) {
        return;
    }
    const bool is_unreliable = packet.channel == engine_net::Channel::Unreliable;
    ChannelStats& stats = is_unreliable ? unreliable : reliable;
    ++stats.received;
    stats.round_trip_ms.push_back(now_ms - sent_ms);
    if (!is_unreliable) {
        return;
    }
    if (last_receive_ms_ >= 0.0 && now_ms - last_receive_ms_ > 1000.0) {
        longest_silence_ms = std::max(longest_silence_ms, now_ms - last_receive_ms_);
        silence_ended_ms_ = now_ms;
    }
    last_receive_ms_ = now_ms;
    if (gate_.is_stale(sequence)) {
        ++stale;
    } else if (newest_sent_ms_ < 0.0 || sequence > newest_tick_) {
        newest_tick_ = sequence;
        newest_sent_ms_ = sent_ms;
    }
}

void LoadClient::apply_newest(double now_ms) {
    if (newest_sent_ms_ < 0.0 || gate_.is_stale(newest_tick_)) {
        return;
    }
    gate_.applied(newest_tick_);
    if (silence_ended_ms_ >= 0.0) {
        const double age = now_ms - newest_sent_ms_;
        oldest_applied_after_silence_ms = std::max(oldest_applied_after_silence_ms, age);
        if (age < 1000.0) {
            fresh_after_silence_ms = std::max(fresh_after_silence_ms, now_ms - silence_ended_ms_);
            silence_ended_ms_ = -1.0;
        }
    }
}

bool LoadClient::step(double now_ms) {
    if (first_step_ms_ < 0.0) {
        first_step_ms_ = now_ms;
        transport_->start();
    }
    for (const engine_net::ClientEvent& event : transport_->poll()) {
        if (std::holds_alternative<engine_net::ClientConnected>(event)) {
            start_ms_ = now_ms;
            setup_ms_ = now_ms - first_step_ms_;
        } else if (const auto* gone = std::get_if<engine_net::ClientDisconnected>(&event)) {
            error = gone->why.text;
        } else if (const auto* packet = std::get_if<engine_net::ClientPacket>(&event)) {
            receive(*packet, now_ms);
        }
    }
    apply_newest(now_ms);
    if (!connected() && error.empty() && now_ms - first_step_ms_ > connect_limit_ms) {
        error = "did not connect in time";
    }
    if (!error.empty()) {
        return false;
    }
    if (!connected()) {
        return true;
    }
    const auto total = static_cast<std::uint32_t>(config_.rate * config_.seconds);
    // Timers are coarse: send every tick that has come due.
    while (tick_ < total && start_ms_ + (1000.0 * tick_ / config_.rate) <= now_ms) {
        send(engine_net::Channel::Unreliable, tick_, now_ms, config_.size);
        ++tick_;
    }
    const auto reliable_total = static_cast<std::uint32_t>(config_.reliable_rate * config_.seconds);
    while (reliable_tick_ < reliable_total && start_ms_ + (1000.0 * reliable_tick_ / config_.reliable_rate) <= now_ms) {
        send(engine_net::Channel::Reliable, reliable_tick_, now_ms, config_.reliable_size);
        ++reliable_tick_;
    }
    return now_ms < start_ms_ + (1000.0 * config_.seconds) + drain_ms;
}

void LoadClient::close() {
    transport_->close();
}

}  // namespace retreat::engine_net_probe
