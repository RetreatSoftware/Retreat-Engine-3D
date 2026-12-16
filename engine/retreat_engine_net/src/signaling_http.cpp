#include "retreat_engine_net/signaling_http.hpp"

#include <httplib.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <array>
#include <filesystem>
#include <thread>
#include <utility>

#include "retreat_engine_net/web_files.hpp"

namespace retreat::engine_net {

namespace {

// Bounds how long a slow client holds a worker thread. Generous: a loaded machine stalls a process for seconds.
constexpr int request_timeout_seconds = 15;

int status_of(NetErrorCode code) {
    return code == NetErrorCode::BadOffer ? 400 : 503;
}

}  // namespace

std::optional<std::string> detect_lan_address() {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return std::nullopt;
    }
    std::optional<std::string> found;
    const SOCKET probe = socket(AF_INET, SOCK_DGRAM, 0);
    if (std::cmp_not_equal(probe, INVALID_SOCKET)) {
        // Connecting a UDP socket only picks a route; 192.0.2.1 is reserved for documentation.
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_port = htons(9);
        inet_pton(AF_INET, "192.0.2.1", &target.sin_addr);
        sockaddr_in local{};
        int size = sizeof(local);
        std::array<char, INET_ADDRSTRLEN> text{};
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API
        if (connect(probe, reinterpret_cast<const sockaddr*>(&target), sizeof(target)) == 0 &&
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API
            getsockname(probe, reinterpret_cast<sockaddr*>(&local), &size) == 0 &&
            inet_ntop(AF_INET, &local.sin_addr, text.data(), text.size()) != nullptr) {
            const std::string address = text.data();
            if (!address.starts_with("127.") && address != "0.0.0.0") {
                found = address;
            }
        }
        closesocket(probe);
    }
    WSACleanup();
    return found;
}

struct SignalingHttpServer::Impl {
    httplib::Server http;
    std::thread listener;
    std::uint16_t port = 0;
};

SignalingHttpServer::SignalingHttpServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

SignalingHttpServer::~SignalingHttpServer() {
    impl_->http.stop();
    if (impl_->listener.joinable()) {
        impl_->listener.join();
    }
}

std::uint16_t SignalingHttpServer::port() const {
    return impl_->port;
}

std::expected<std::unique_ptr<SignalingHttpServer>, NetError> SignalingHttpServer::start(
    const SignalingHttpConfig& config, WebRtcServer& server) {
    auto impl = std::make_unique<Impl>();
    impl->http.set_payload_max_length(max_offer_bytes);
    impl->http.set_read_timeout(request_timeout_seconds);
    impl->http.set_write_timeout(request_timeout_seconds);
    impl->http.Post("/rtc", [&server](const httplib::Request& request, httplib::Response& response) {
        // Not a "simple" request type: another web page cannot post it without a preflight this server never grants,
        // so it cannot use up the join slots.
        if (request.get_header_value("Content-Type") != "application/sdp") {
            response.status = 415;
            response.set_content("send the offer as Content-Type: application/sdp", "text/plain");
            return;
        }
        const auto answer = server.accept_offer(request.body);
        if (answer) {
            response.set_content(*answer, "application/sdp");
        } else {
            response.status = status_of(answer.error().code);
            response.set_content(answer.error().message, "text/plain");
        }
    });
    if (!config.web_root.empty()) {
        if (std::error_code error; !std::filesystem::is_directory(config.web_root, error)) {
            return std::unexpected(
                NetError{.code = NetErrorCode::Port, .message = "no such folder to serve: " + config.web_root});
        }
        impl->http.Get(".*", [root = config.web_root](const httplib::Request& request, httplib::Response& response) {
            // Nothing is cached: a rebuilt game must be what the next reload gets.
            response.set_header("Cache-Control", "no-store");
            response.set_header("Vary", "Accept-Encoding");
            response.set_header("X-Content-Type-Options", "nosniff");
            // The web build may carry a website's offer file; a page served from here joins here.
            if (request.path == "/retreat-server.json") {
                response.set_content(R"({"server_id":null})", "application/json");
                return;
            }
            const auto file = open_web_file(root, request.path, request.get_header_value("Accept-Encoding"));
            if (!file) {
                response.status = 404;
                response.set_content("Not Found", "text/plain; charset=utf-8");
                return;
            }
            if (!file->encoding.empty()) {
                response.set_header("Content-Encoding", file->encoding);
            }
            response.set_content(file->bytes, file->content_type);
        });
    }
    int port = config.port;
    const bool bound = config.port == 0 ? (port = impl->http.bind_to_any_port(config.bind_address)) > 0
                                        : impl->http.bind_to_port(config.bind_address, port);
    if (!bound) {
        return std::unexpected(NetError{.code = NetErrorCode::Port,
                                        .message = "cannot listen on TCP " + config.bind_address + ":" +
                                                   std::to_string(config.port) + "; is it in use?"});
    }
    impl->port = static_cast<std::uint16_t>(port);
    impl->listener = std::thread([raw = impl.get()]() { raw->http.listen_after_bind(); });
    impl->http.wait_until_ready();
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): the constructor is private, make_unique cannot call it
    return std::unique_ptr<SignalingHttpServer>(new SignalingHttpServer(std::move(impl)));
}

}  // namespace retreat::engine_net
