#include "retreat_engine_site/relay.hpp"

#include <curl/curl.h>
#include <winsock2.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <print>
#include <random>
#include <thread>
#include <utility>

#include "retreat_engine_site/http.hpp"
#include "retreat_engine_site/relay_messages.hpp"

namespace retreat::engine_site {
namespace {

using Clock = std::chrono::steady_clock;
using Easy = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
using Headers = std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)>;

// How often the thread looks for a stop request while the socket is quiet.
// How long the relay thread waits on its socket before it looks at the stop flag again (RelayConfig::poll_interval).
// The website pings every 20 s; this long without anything means the connection is gone.
constexpr std::chrono::seconds silence_limit{60};
constexpr long connect_timeout_seconds = 10;
constexpr std::size_t max_message_bytes = std::size_t{64} * 1024;

int stop_requested(void* flag, curl_off_t /*dl*/, curl_off_t /*dn*/, curl_off_t /*ul*/, curl_off_t /*un*/) {
    return static_cast<const std::atomic<bool>*>(flag)->load() ? 1 : 0;
}

void wait_for_socket(curl_socket_t socket, bool writing, std::chrono::milliseconds poll_interval) {
    fd_set set{};
    FD_ZERO(&set);
    FD_SET(socket, &set);
    const auto microseconds = std::chrono::duration_cast<std::chrono::microseconds>(poll_interval).count();
    const timeval limit{.tv_sec = static_cast<long>(microseconds / 1'000'000),
                        .tv_usec = static_cast<long>(microseconds % 1'000'000)};
    select(0, writing ? nullptr : &set, writing ? &set : nullptr, nullptr, &limit);
}

struct Waiting {
    RelayOffer offer;
    Clock::time_point received;
};

// One connected WebSocket.
class Socket {
public:
    [[nodiscard]] static std::expected<Socket, std::string> connect(const PlatformConfig& platform,
                                                                    const std::string& url,
                                                                    const std::atomic<bool>& stop,
                                                                    std::chrono::milliseconds poll_interval) {
        init_curl();
        Easy easy(curl_easy_init(), &curl_easy_cleanup);
        if (!easy) {
            return std::unexpected(std::string("libcurl could not start a connection"));
        }
        const std::string authorization = "Authorization: Bearer " + platform.server_key;
        Headers headers(curl_slist_append(nullptr, authorization.c_str()), &curl_slist_free_all);
        CURL* handle = easy.get();
        curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
        curl_easy_setopt(handle, CURLOPT_CONNECT_ONLY, 2L);  // WebSocket upgrade, then curl_ws_*
        curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, connect_timeout_seconds);
        curl_easy_setopt(handle, CURLOPT_TIMEOUT, connect_timeout_seconds);
        curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, &stop_requested);
        curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &stop);
        const CURLcode result = curl_easy_perform(handle);
        if (result != CURLE_OK) {
            long status = 0;
            curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
            return std::unexpected(status >= 400 ? std::format("the website answered HTTP {}{}", status,
                                                               status == 401 ? " (server key refused)" : "")
                                                 : std::string(curl_easy_strerror(result)));
        }
        auto socket = CURL_SOCKET_BAD;
        curl_easy_getinfo(handle, CURLINFO_ACTIVESOCKET, &socket);
        // The limit was for connecting: libcurl would also apply it to later pongs and the close frame.
        curl_easy_setopt(handle, CURLOPT_TIMEOUT, 0L);
        return Socket(std::move(headers), std::move(easy), socket, poll_interval);
    }

    // The next whole text message, nothing when none is there yet, or why the connection ended.
    [[nodiscard]] std::expected<std::optional<std::string>, std::string> receive() {
        std::array<char, 4096> buffer{};
        while (true) {
            std::size_t length = 0;
            const curl_ws_frame* frame = nullptr;
            const CURLcode result = curl_ws_recv(easy_.get(), buffer.data(), buffer.size(), &length, &frame);
            if (result == CURLE_AGAIN) {
                return std::nullopt;
            }
            if (result != CURLE_OK || frame == nullptr) {
                return std::unexpected(std::string(curl_easy_strerror(result)));
            }
            heard_ = Clock::now();
            if ((frame->flags & CURLWS_CLOSE) != 0) {
                return std::unexpected(std::string("the website closed the connection"));
            }
            if ((frame->flags & (CURLWS_PING | CURLWS_PONG)) != 0) {
                continue;  // libcurl answers pings itself
            }
            partial_.append(buffer.data(), length);
            if (partial_.size() > max_message_bytes) {
                return std::unexpected(std::string("the website sent an oversized message"));
            }
            if (frame->bytesleft == 0 && (frame->flags & CURLWS_CONT) == 0) {
                return std::exchange(partial_, {});
            }
        }
    }

    [[nodiscard]] bool send(std::string_view text, unsigned int flags, const std::atomic<bool>& stop) {
        const Clock::time_point limit = Clock::now() + std::chrono::seconds(connect_timeout_seconds);
        std::size_t done = 0;
        do {
            std::size_t sent = 0;
            const CURLcode result = curl_ws_send(easy_.get(), text.data() + done, text.size() - done, &sent, 0, flags);
            done += sent;
            if (result == CURLE_AGAIN) {
                wait_for_socket(socket_, true, poll_interval_);
            } else if (result != CURLE_OK) {
                return false;
            }
        } while (done < text.size() && Clock::now() < limit && !(stop && (flags & CURLWS_CLOSE) == 0));
        return done == text.size();
    }

    void wait() const {
        wait_for_socket(socket_, false, poll_interval_);
    }
    [[nodiscard]] bool silent() const {
        return Clock::now() - heard_ > silence_limit;
    }

private:
    Socket(Headers headers, Easy easy, curl_socket_t socket, std::chrono::milliseconds poll_interval)
        : headers_(std::move(headers)),
          easy_(std::move(easy)),
          socket_(socket),
          poll_interval_(poll_interval),
          heard_(Clock::now()) {}

    Headers headers_;  // the handle points into it, so it is destroyed after the handle
    Easy easy_;
    curl_socket_t socket_;
    std::chrono::milliseconds poll_interval_;
    Clock::time_point heard_;
    std::string partial_;
};

}  // namespace

class RelayClient::Impl {
public:
    explicit Impl(RelayConfig config) : config_(std::move(config)), thread_([this] { run(); }) {}
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        {
            const std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }

private:
    void run() {
        const std::string url = relay_url(config_.platform.base_url, config_.nonce);
        std::mt19937 random(std::random_device{}());
        std::uint32_t failures = 0;
        std::string last_error;
        while (!stop_) {
            auto socket = Socket::connect(config_.platform, url, stop_, config_.poll_interval);
            std::string error;
            if (socket) {
                error = serve(*socket, failures);
            } else {
                error = socket.error();
            }
            if (stop_) {
                break;
            }
            // Said once per cause, not on every retry of an outage.
            if (error != last_error) {
                std::println(stderr, "retreat-relay: no relay ({}); new website joins wait, retrying", error);
                last_error = error;
            }
            const auto jitter = std::generate_canonical<double, 16>(random);
            std::unique_lock lock(mutex_);
            const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(relay_backoff(failures++, jitter) *
                                                                                    config_.backoff_scale);
            wake_.wait_for(lock, wait, [this] { return stop_.load(); });
        }
    }

    // Serves one connection until it ends; returns why.
    std::string serve(Socket& socket, std::uint32_t& failures) {
        std::deque<Waiting> offers;
        while (!stop_) {
            auto received = socket.receive();
            if (!received) {
                return received.error();
            }
            if (*received) {
                const auto message = parse_relay_message(**received);
                if (!message) {
                    return message.error();
                }
                if (const auto* registered = std::get_if<RelayRegistered>(&*message)) {
                    failures = 0;
                    std::println("retreat-relay: registered as server {}", registered->server_id);
                    std::fflush(stdout);
                    if (config_.registered) {
                        config_.registered(registered->server_id);
                    }
                } else {
                    offers.push_back({.offer = std::get<RelayOffer>(*message), .received = Clock::now()});
                }
                continue;  // read everything waiting before the slow answering
            }
            if (!offers.empty()) {
                const Waiting waiting = std::move(offers.front());
                offers.pop_front();
                // Nobody waits for a stale one, and its peer connection would only take a slot.
                if (Clock::now() - waiting.received >= waiting.offer.timeout) {
                    continue;
                }
                const auto answer = config_.answer(waiting.offer.sdp);
                const std::string reply = answer ? relay_answer(waiting.offer.request_id, *answer)
                                                 : relay_refusal(waiting.offer.request_id, 503, answer.error());
                if (!socket.send(reply, CURLWS_TEXT, stop_)) {
                    return "sending to the website failed";
                }
                continue;
            }
            if (socket.silent()) {
                return "nothing from the website for 60 s";
            }
            socket.wait();
        }
        static_cast<void>(socket.send({}, CURLWS_CLOSE, stop_));
        return "stopping";
    }

    RelayConfig config_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> stop_ = false;
    std::thread thread_;  // last: it uses everything above
};

RelayClient::RelayClient(RelayConfig config) : impl_(std::make_unique<Impl>(std::move(config))) {}

RelayClient::~RelayClient() = default;

std::string new_relay_nonce() {
    std::random_device random;
    std::string nonce;
    for (int word = 0; word < 4; ++word) {
        nonce += std::format("{:08x}", static_cast<std::uint32_t>(random()));
    }
    return nonce;
}

}  // namespace retreat::engine_site
