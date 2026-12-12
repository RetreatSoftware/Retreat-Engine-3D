// The native probe.
//   retreat_engine_net_probe server [--http 0] [--udp 0] [--bind <address>] [--web <dir>]
//   retreat_engine_net_probe client [--url http://127.0.0.1:8480] [--count 1] [--seconds 10] [--rate 64]
//                                   [--size 1100] [--reliable-rate 4] [--reliable-size 200] [--end close|abrupt]
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// windows.h first.
#include <timeapi.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <map>
#include <memory>
#include <print>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "load.hpp"
#include "retreat_engine_net/signaling_http.hpp"
#include "retreat_engine_net/webrtc_client.hpp"
#include "retreat_engine_net/webrtc_server.hpp"

namespace {

using namespace retreat::engine_net;
using retreat::engine_net_probe::ChannelStats;
using retreat::engine_net_probe::LoadClient;
using retreat::engine_net_probe::LoadConfig;
using retreat::engine_net_probe::silence_line;

using Options = std::map<std::string, std::string>;

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int number(const Options& options, const std::string& name) {
    const std::string& text = options.at(name);
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        std::println(stderr, "{} needs a number, got `{}`", name, text);
        std::exit(2);
    }
    return value;
}

int serve(const Options& options) {
    WebRtcServerConfig config;
    config.udp_port = static_cast<std::uint16_t>(number(options, "--udp"));
    config.bind_address = options.at("--bind");
    auto server = WebRtcServer::start(config);
    if (!server) {
        std::println(stderr, "{}", server.error().message);
        return 1;
    }
    SignalingHttpConfig http_config;
    http_config.port = static_cast<std::uint16_t>(number(options, "--http"));
    http_config.web_root = options.at("--web");
    if (!config.bind_address.empty()) {
        http_config.bind_address = config.bind_address;
    }
    const auto http = SignalingHttpServer::start(http_config, **server);
    if (!http) {
        std::println(stderr, "{}", http.error().message);
        return 1;
    }
    std::println("probe server: http {} udp {}", (*http)->port(), (*server)->udp_port());
    std::fflush(stdout);
    std::uint64_t skipped = 0;
    std::size_t clients = 0;
    double reported_ms = now_ms();
    while (true) {
        for (ServerEvent& event : (*server)->poll()) {
            if (const auto* joined = std::get_if<ServerConnected>(&event)) {
                ++clients;
                std::println("connected {} ({} now)", joined->connection, clients);
            } else if (const auto* left = std::get_if<ServerDisconnected>(&event)) {
                --clients;
                std::println("disconnected {} at {:.0f}: {}", left->connection, now_ms(), left->why.text);
            } else if (const auto* packet = std::get_if<ServerPacket>(&event)) {
                if (packet->channel == Channel::Unreliable && (*server)->unreliable_backlogged(packet->from)) {
                    ++skipped;
                } else {
                    (*server)->send(packet->from, packet->channel, packet->bytes);
                }
            }
        }
        if (now_ms() - reported_ms > 5000.0) {
            reported_ms = now_ms();
            const TransportStats stats = (*server)->stats();
            std::println("stats sent={} received={} oversized={} dropped={} echoes_skipped={}", stats.bytes_sent,
                         stats.bytes_received, stats.oversized, stats.receive_dropped, skipped);
        }
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

int load(const Options& options) {
    LoadConfig config;
    config.seconds = number(options, "--seconds");
    config.rate = number(options, "--rate");
    config.size = static_cast<std::size_t>(number(options, "--size"));
    config.reliable_rate = number(options, "--reliable-rate");
    config.reliable_size = static_cast<std::size_t>(number(options, "--reliable-size"));
    const int count = number(options, "--count");
    WebRtcClientConfig client_config;
    client_config.signaling_url = options.at("--url");
    std::vector<std::unique_ptr<LoadClient>> clients;
    clients.reserve(static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        clients.push_back(std::make_unique<LoadClient>(config, connect_webrtc(client_config)));
    }
    for (bool running = true; running;) {
        running = false;
        for (auto& client : clients) {
            running = client->step(now_ms()) || running;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ChannelStats unreliable;
    ChannelStats reliable;
    int connected = 0;
    double setup = 0.0;
    std::uint32_t stale = 0;
    double silence = 0.0;
    double age = 0.0;
    double fresh = 0.0;
    std::string error;
    for (const auto& client : clients) {
        connected += client->connected() ? 1 : 0;
        setup = std::max(setup, client->setup_ms());
        unreliable.merge(client->unreliable);
        reliable.merge(client->reliable);
        stale += client->stale;
        silence = std::max(silence, client->longest_silence_ms);
        age = std::max(age, client->oldest_applied_after_silence_ms);
        fresh = client->fresh_after_ms() < 0.0 || fresh < 0.0 ? -1.0 : std::max(fresh, client->fresh_after_ms());
        if (!client->error.empty()) {
            error = client->error;
        }
    }
    std::println("connected {} of {} client(s); setup_ms max={:.0f}", connected, count, setup);
    std::println("{}", unreliable.line("unreliable"));
    std::println("{}", reliable.line("reliable"));
    std::println("{}", silence_line(stale, silence, age, fresh));
    if (!error.empty()) {
        std::println("error: {}", error);
    }
    std::fflush(stdout);
    if (options.at("--end") == "abrupt") {
        std::_Exit(0);
    }
    for (auto& client : clients) {
        client->close();
    }
    return connected == count && error.empty() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        Options options{{"--http", "0"},
                        {"--udp", "0"},
                        {"--bind", ""},
                        {"--web", ""},
                        {"--url", "http://127.0.0.1:8480"},
                        {"--count", "1"},
                        {"--seconds", "10"},
                        {"--rate", "64"},
                        {"--size", "1100"},
                        {"--reliable-rate", "4"},
                        {"--reliable-size", "200"},
                        {"--end", "close"}};
        const std::string mode = argc > 1 ? argv[1] : "";
        for (int index = 2; index + 1 < argc; index += 2) {
            if (!options.contains(argv[index])) {
                std::println(stderr, "unknown option {}", argv[index]);
                return 2;
            }
            options[argv[index]] = argv[index + 1];
        }
        timeBeginPeriod(1);
        if (mode == "server") {
            return serve(options);
        }
        if (mode == "client") {
            return load(options);
        }
        std::println(stderr, "usage: retreat_engine_net_probe server|client [options]");
        return 2;
    } catch (const std::exception& error) {
        std::fputs(error.what(), stderr);
        return 1;
    }
}
