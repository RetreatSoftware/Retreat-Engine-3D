// Spike server: HTTP signaling (POST /rtc: SDP offer in, SDP answer out) on cpp-httplib, data channels on
// libdatachannel with every client on one UDP port, every message echoed. Also serves the web client.
//   spike_server [--http 8480] [--udp 8481] [--web <dir>] [--https 8483 --cert <pem> --key <pem>]
#include <httplib.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <rtc/rtc.hpp>
#include <string>
#include <thread>
#include <vector>

#include "sctp.hpp"

namespace {

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Peer {
    std::shared_ptr<rtc::PeerConnection> connection;
    std::vector<std::shared_ptr<rtc::DataChannel>> channels;
    double last_message_ms = 0;
    bool gone = false;
};

std::mutex peers_mutex;
std::map<int, Peer> peers;
std::atomic<std::uint64_t> echoed{0};

std::string state_name(rtc::PeerConnection::State state) {
    using State = rtc::PeerConnection::State;
    switch (state) {
        case State::Connected:
            return "connected";
        case State::Disconnected:
            return "disconnected";
        case State::Failed:
            return "failed";
        case State::Closed:
            return "closed";
        default:
            return "other";
    }
}

void watch_channel(int id, const std::shared_ptr<rtc::DataChannel>& channel) {
    const std::weak_ptr<rtc::DataChannel> weak = channel;
    channel->onMessage([id, weak](rtc::message_variant message) {
        const auto open = weak.lock();
        if (!open || !open->isOpen()) {
            return;
        }
        if (const auto* bytes = std::get_if<rtc::binary>(&message)) {
            // Unreliable state is worth nothing late: drop it rather than queue it behind a backlog.
            const auto reliability = open->reliability();
            if ((reliability.maxRetransmits || reliability.maxPacketLifeTime) && open->bufferedAmount() > 0) {
                return;
            }
            open->send(*bytes);
            ++echoed;
        }
        const std::lock_guard lock(peers_mutex);
        if (const auto found = peers.find(id); found != peers.end()) {
            found->second.last_message_ms = now_ms();
        }
    });
    channel->onClosed([id]() { std::printf("peer %d channel closed at %.0f\n", id, now_ms()); });
}

/** Answers one offer. Blocks the HTTP thread until the local candidates are gathered. */
std::string answer(const std::string& offer, int udp_port, const std::string& bind) {
    static std::atomic<int> next_id{1};
    const int id = next_id++;
    rtc::Configuration config;
    config.enableIceUdpMux = true;
    config.portRangeBegin = static_cast<std::uint16_t>(udp_port);
    config.portRangeEnd = static_cast<std::uint16_t>(udp_port);
    config.maxMessageSize = 65536;
    if (!bind.empty()) {
        config.bindAddress = bind;
    }
    auto connection = std::make_shared<rtc::PeerConnection>(config);
    auto gathered = std::make_shared<std::promise<void>>();
    connection->onGatheringStateChange([gathered](rtc::PeerConnection::GatheringState state) {
        if (state == rtc::PeerConnection::GatheringState::Complete) {
            gathered->set_value();
        }
    });
    connection->onStateChange([id](rtc::PeerConnection::State state) {
        const double at = now_ms();
        const std::lock_guard lock(peers_mutex);
        const auto found = peers.find(id);
        if (found == peers.end()) {
            return;
        }
        const double silent = found->second.last_message_ms > 0 ? at - found->second.last_message_ms : -1;
        std::printf("peer %d %s (%.0f ms after its last message)\n", id, state_name(state).c_str(), silent);
        if (state == rtc::PeerConnection::State::Failed || state == rtc::PeerConnection::State::Closed ||
            state == rtc::PeerConnection::State::Disconnected) {
            found->second.gone = true;
        }
    });
    connection->onDataChannel([id](const std::shared_ptr<rtc::DataChannel>& channel) {
        watch_channel(id, channel);
        const std::lock_guard lock(peers_mutex);
        peers[id].channels.push_back(channel);
    });
    {
        const std::lock_guard lock(peers_mutex);
        peers[id].connection = connection;
    }
    auto ready = gathered->get_future();
    connection->setRemoteDescription(rtc::Description(offer, rtc::Description::Type::Offer));
    if (ready.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
        return "";
    }
    return std::string(*connection->localDescription());
}

/** CPU seconds this process has used. */
double cpu_seconds() {
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user);
    const auto seconds = [](const FILETIME& time) {
        return static_cast<double>((static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime) * 1e-7;
    };
    return seconds(kernel) + seconds(user);
}

}  // namespace

int main(int argc, char** argv) {
    std::map<std::string, std::string> options{{"--http", "8480"}, {"--udp", "8481"}, {"--https", "0"}};
    for (int index = 1; index + 1 < argc; index += 2) {
        options[argv[index]] = argv[index + 1];
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const int udp_port = std::stoi(options["--udp"]);

    spike::apply_sctp_settings();
    std::atomic<bool> quit{false};
    const std::string bind = options["--bind"];
    const auto routes = [&](httplib::Server& server) {
        server.Post("/rtc", [udp_port, bind](const httplib::Request& request, httplib::Response& response) {
            response.set_header("Access-Control-Allow-Origin", "*");
            response.set_content(answer(request.body, udp_port, bind), "application/sdp");
        });
        server.Get("/stats", [](const httplib::Request&, httplib::Response& response) {
            const std::lock_guard lock(peers_mutex);
            response.set_header("Access-Control-Allow-Origin", "*");
            response.set_content("peers=" + std::to_string(peers.size()) + " echoed=" + std::to_string(echoed.load()) +
                                     " cpu_seconds=" + std::to_string(cpu_seconds()),
                                 "text/plain");
        });
        server.Post("/quit", [&quit](const httplib::Request&, httplib::Response&) { quit = true; });
        server.set_post_routing_handler([](const httplib::Request& request, httplib::Response& response) {
            if (request.has_param("public")) {
                response.set_header("Content-Security-Policy", "treat-as-public-address");
            }
        });
        if (!options["--web"].empty()) {
            server.set_mount_point("/", options["--web"]);
        }
    };

    httplib::Server http;
    routes(http);
    std::thread http_thread([&]() { http.listen("0.0.0.0", std::stoi(options["--http"])); });
    std::unique_ptr<httplib::SSLServer> https;
    std::thread https_thread;
    if (options["--https"] != "0") {
        https = std::make_unique<httplib::SSLServer>(options["--cert"].c_str(), options["--key"].c_str());
        routes(*https);
        https_thread = std::thread([&]() { https->listen("0.0.0.0", std::stoi(options["--https"])); });
    }
    std::printf("spike server: http %s udp %d\n", options["--http"].c_str(), udp_port);

    while (!quit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::vector<Peer> dead;
        {
            const std::lock_guard lock(peers_mutex);
            for (auto iterator = peers.begin(); iterator != peers.end();) {
                if (iterator->second.gone) {
                    dead.push_back(std::move(iterator->second));
                    iterator = peers.erase(iterator);
                } else {
                    ++iterator;
                }
            }
        }
        // Destroyed here, outside the lock and outside libdatachannel's own callbacks.
        dead.clear();
    }
    http.stop();
    http_thread.join();
    if (https) {
        https->stop();
        https_thread.join();
    }
    std::map<int, Peer> left;
    {
        const std::lock_guard lock(peers_mutex);
        left.swap(peers);
    }
    left.clear();
    rtc::Cleanup().wait();
    return 0;
}
