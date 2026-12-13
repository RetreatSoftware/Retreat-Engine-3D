#include "retreat_engine_net/signaling_http.hpp"

#include <httplib.h>

#include <thread>
#include <utility>

namespace retreat::engine_net {

namespace {

// Bounds how long a slow client holds a worker thread. Generous: a loaded machine stalls a process for seconds.
constexpr int request_timeout_seconds = 15;

int status_of(NetErrorCode code) {
    return code == NetErrorCode::BadOffer ? 400 : 503;
}

}  // namespace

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
    if (!config.web_root.empty() && !impl->http.set_mount_point("/", config.web_root)) {
        return std::unexpected(
            NetError{.code = NetErrorCode::Port, .message = "no such folder to serve: " + config.web_root});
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
