// Spike native client: `--count` connections in one process, each sending `--rate` state and control
// messages a second; prints round trip percentiles, loss and setup time.
//   spike_client [--server 127.0.0.1:8480] [--count 1] [--seconds 10] [--rate 64] [--state 1100]
//                [--control 1100] [--end close|abrupt]
#include <httplib.h>
#include <timeapi.h>
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <rtc/rtc.hpp>
#include <string>
#include <thread>
#include <vector>

#include "message.hpp"
#include "sctp.hpp"

namespace {

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Client {
    std::mutex mutex;
    std::shared_ptr<rtc::PeerConnection> connection;
    std::shared_ptr<rtc::DataChannel> state;
    std::shared_ptr<rtc::DataChannel> control;
    spike::ChannelStats state_stats;
    spike::ChannelStats control_stats;
    std::promise<double> opened;
    double setup_ms = -1;
    double started_ms = 0;
    double last_state_ms = 0;
};

// 0: unreliable messages are never retransmitted; else they are dropped this many ms after being queued.
int lifetime_ms = 0;

std::shared_ptr<rtc::DataChannel> open_channel(rtc::PeerConnection& connection, const char* label, bool reliable) {
    rtc::DataChannelInit init;
    if (!reliable) {
        init.reliability.unordered = true;
        if (lifetime_ms > 0) {
            init.reliability.maxPacketLifeTime = std::chrono::milliseconds(lifetime_ms);
        } else {
            init.reliability.maxRetransmits = 0;
        }
    }
    return connection.createDataChannel(label, init);
}

void receive_into(rtc::DataChannel& channel, Client& client, spike::ChannelStats& stats) {
    channel.onMessage([&client, &stats](rtc::message_variant message) {
        if (const auto* bytes = std::get_if<rtc::binary>(&message)) {
            const std::lock_guard lock(client.mutex);
            const double now = now_ms();
            // Report silences, so an outage shows when (and whether) state came back.
            if (&stats == &client.state_stats) {
                if (client.last_state_ms > 0 && now - client.last_state_ms > 1000) {
                    std::printf("event state silent %.0f ms, back at %.1f s\n", now - client.last_state_ms,
                                (now - client.started_ms) / 1000);
                }
                client.last_state_ms = now;
            }
            stats.receive(bytes->data(), bytes->size(), now);
        }
    });
}

/** Offer and answer over one HTTP request; the offer carries no candidates (the server learns our address). */
bool connect(Client& client, const std::string& server) {
    const double started = now_ms();
    rtc::Configuration config;
    config.disableAutoNegotiation = true;
    config.maxMessageSize = 65536;
    client.connection = std::make_shared<rtc::PeerConnection>(config);
    client.state = open_channel(*client.connection, "state", false);
    client.control = open_channel(*client.connection, "control", true);
    receive_into(*client.state, client, client.state_stats);
    receive_into(*client.control, client, client.control_stats);
    client.started_ms = started;
    client.connection->onStateChange([started](rtc::PeerConnection::State state) {
        std::printf("event connection state %d at %.1f s\n", static_cast<int>(state), (now_ms() - started) / 1000);
    });
    client.control->onOpen([&client, started]() { client.opened.set_value(now_ms() - started); });
    client.connection->setLocalDescription(rtc::Description::Type::Offer);

    httplib::Client http("http://" + server);
    const auto response = http.Post("/rtc", std::string(*client.connection->localDescription()), "application/sdp");
    if (!response || response->status != 200 || response->body.empty()) {
        std::printf("signaling failed\n");
        return false;
    }
    client.connection->setRemoteDescription(rtc::Description(response->body, rtc::Description::Type::Answer));
    auto opened = client.opened.get_future();
    if (opened.wait_for(std::chrono::seconds(15)) != std::future_status::ready) {
        std::printf("channels did not open\n");
        return false;
    }
    client.setup_ms = opened.get();
    return true;
}

void print(const char* name, spike::ChannelStats& stats) {
    const double lost = stats.sent > 0 ? 100.0 * (stats.sent - stats.received) / stats.sent : 0;
    std::printf("%s sent=%u received=%u lost=%.2f%% out_of_order=%u rtt_ms p50=%.1f p95=%.1f p99=%.1f max=%.1f\n", name,
                stats.sent, stats.received, lost, stats.out_of_order, stats.percentile(0.5), stats.percentile(0.95),
                stats.percentile(0.99), stats.percentile(1.0));
}

}  // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> options{{"--server", "127.0.0.1:8480"},
                                               {"--count", "1"},
                                               {"--seconds", "10"},
                                               {"--rate", "64"},
                                               {"--state", "1100"},
                                               {"--control", "1100"},
                                               {"--end", "close"},
                                               {"--control-rate", "64"},
                                               {"--lifetime", "100"}};
    for (int index = 1; index + 1 < argc; index += 2) {
        options[argv[index]] = argv[index + 1];
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    timeBeginPeriod(1);
    spike::apply_sctp_settings();

    lifetime_ms = std::stoi(options["--lifetime"]);
    const int count = std::stoi(options["--count"]);
    std::vector<std::unique_ptr<Client>> clients;
    std::vector<double> setups;
    for (int index = 0; index < count; ++index) {
        clients.push_back(std::make_unique<Client>());
        if (!connect(*clients.back(), options["--server"])) {
            return 1;
        }
        setups.push_back(clients.back()->setup_ms);
    }
    std::sort(setups.begin(), setups.end());
    std::printf("connected %d client(s); setup_ms median=%.0f max=%.0f\n", count, setups[setups.size() / 2],
                setups.back());

    const int rate = std::stoi(options["--rate"]);
    const int ticks = rate * std::stoi(options["--seconds"]);
    const auto state_size = static_cast<std::size_t>(std::stoi(options["--state"]));
    const auto control_size = static_cast<std::size_t>(std::stoi(options["--control"]));
    const auto start = std::chrono::steady_clock::now();
    for (int tick = 0; tick < ticks; ++tick) {
        std::this_thread::sleep_until(start + std::chrono::microseconds(1'000'000LL * tick / rate));
        for (auto& client : clients) {
            if (!client->state->isOpen() || !client->control->isOpen()) {
                continue;
            }
            const auto sequence = static_cast<std::uint32_t>(tick);
            if (client->state->bufferedAmount() == 0) {
                client->state->send(spike::make_message(sequence, now_ms(), state_size));
            }
            const std::lock_guard lock(client->mutex);
            ++client->state_stats.sent;
        }
        // Control messages go out at their own, usually lower, rate.
        const int control_rate = std::stoi(options["--control-rate"]);
        if ((tick * control_rate) / rate == ((tick + 1) * control_rate) / rate) {
            continue;
        }
        for (auto& client : clients) {
            if (!client->control->isOpen()) {
                continue;
            }
            client->control->send(spike::make_message(static_cast<std::uint32_t>(tick), now_ms(), control_size));
            const std::lock_guard lock(client->mutex);
            ++client->control_stats.sent;
        }
    }
    if (options["--end"] == "abrupt") {
        std::printf("ending without close\n");
        std::_Exit(0);
    }
    // Let the last echoes (and the reliable channel's retransmissions) arrive.
    std::this_thread::sleep_for(std::chrono::seconds(3));

    spike::ChannelStats state;
    spike::ChannelStats control;
    for (auto& client : clients) {
        const std::lock_guard lock(client->mutex);
        state.merge(client->state_stats);
        control.merge(client->control_stats);
    }
    print("state  ", state);
    print("control", control);
    const double closing = now_ms();
    for (auto& client : clients) {
        client->connection->close();
    }
    std::printf("closed at %.0f\n", closing);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    clients.clear();
    rtc::Cleanup().wait();
    return 0;
}
