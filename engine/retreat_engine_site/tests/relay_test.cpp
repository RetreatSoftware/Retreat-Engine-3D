// The relay client against a fake website (libdatachannel's WebSocket server): registration, an offer answered, a
// refusal, an expired offer dropped, reconnecting after the site restarts, and no site at all.
#include "retreat_engine_site/relay.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <rtc/rtc.hpp>
#include <string>
#include <variant>
#include <vector>

namespace retreat::engine_site {
namespace {

using namespace std::chrono_literals;
using Json = nlohmann::json;

class FakeRelaySite {
public:
    explicit FakeRelaySite(std::uint16_t port = 0) {
        rtc::WebSocketServer::Configuration config;
        config.port = port;
        config.bindAddress = "127.0.0.1";
        server_ = std::make_unique<rtc::WebSocketServer>(config);
        server_->onClient([this](std::shared_ptr<rtc::WebSocket> socket) {
            socket->onOpen([this, weak = std::weak_ptr<rtc::WebSocket>(socket)] {
                const auto open = weak.lock();
                if (!open) {
                    return;
                }
                const std::scoped_lock lock(mutex_);
                path_ = open->path().value_or("");
                open->send(std::string(R"({"type":"registered","server_id":")") + std::string(32, 'b') + R"("})");
                ++connections_;
                changed_.notify_all();
            });
            socket->onMessage([this](rtc::message_variant message) {
                const std::scoped_lock lock(mutex_);
                received_.push_back(std::get<std::string>(message));
                changed_.notify_all();
            });
            const std::scoped_lock lock(mutex_);
            socket_ = std::move(socket);
        });
    }

    [[nodiscard]] std::uint16_t port() const {
        return server_->port();
    }
    [[nodiscard]] bool wait_connected() {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, 15s, [this] { return connections_ > 0; });
    }
    [[nodiscard]] std::string path() {
        const std::scoped_lock lock(mutex_);
        return path_;
    }
    void offer(int request_id, const std::string& sdp, int timeout_ms) {
        const std::scoped_lock lock(mutex_);
        socket_->send(
            Json{{"type", "offer"}, {"request_id", request_id}, {"sdp", sdp}, {"timeout_ms", timeout_ms}}.dump());
    }
    [[nodiscard]] Json next() {
        std::unique_lock lock(mutex_);
        if (!changed_.wait_for(lock, 10s, [this] { return !received_.empty(); })) {
            return {};
        }
        Json message = Json::parse(received_.front());
        received_.pop_front();
        return message;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::string> received_;
    std::string path_;
    int connections_ = 0;
    std::shared_ptr<rtc::WebSocket> socket_;
    std::unique_ptr<rtc::WebSocketServer> server_;  // last: destroyed first, so no callback runs on dead members
};

RelayConfig config_for(std::uint16_t port) {
    return {.platform = {.base_url = "http://127.0.0.1:" + std::to_string(port), .server_key = "rsk_test"},
            .nonce = std::string(32, 'c'),
            .answer = [](std::string_view sdp) -> std::expected<std::string, std::string> {
                if (sdp == "bad") {
                    return std::unexpected(std::string("no room"));
                }
                return "answer to " + std::string(sdp);
            },
            .registered = {},
            .backoff_scale = 0.01,  // a reconnect after 10 ms at most, not 1 s
            .poll_interval = 2ms};
}

TEST(RelayClientTest, AnswersRefusesAndDropsStaleOffers) {
    FakeRelaySite site;
    const RelayClient relay(config_for(site.port()));
    ASSERT_TRUE(site.wait_connected());
    EXPECT_EQ(site.path(), "/api/v1/game/relay?nonce=" + std::string(32, 'c'));
    site.offer(1, "one", 5000);
    EXPECT_EQ(site.next(), (Json{{"type", "answer"}, {"request_id", 1}, {"sdp", "answer to one"}}));
    site.offer(2, "bad", 5000);
    EXPECT_EQ(site.next()["type"], "refuse");
    site.offer(3, "late", 0);
    site.offer(4, "four", 5000);
    EXPECT_EQ(site.next()["request_id"], 4);
}

TEST(RelayClientTest, ComesBackAfterTheSiteRestarts) {
    auto site = std::make_unique<FakeRelaySite>();
    const std::uint16_t port = site->port();
    const RelayClient relay(config_for(port));
    ASSERT_TRUE(site->wait_connected());
    site.reset();
    site = std::make_unique<FakeRelaySite>(port);
    ASSERT_TRUE(site->wait_connected());
    site->offer(5, "again", 5000);
    EXPECT_EQ(site->next()["request_id"], 5);
}

TEST(RelayClientTest, StopsQuicklyWithoutASite) {
    const auto before = std::chrono::steady_clock::now();
    {
        const RelayClient relay(config_for(1));
    }
    EXPECT_LT(std::chrono::steady_clock::now() - before, 5s);
}

}  // namespace
}  // namespace retreat::engine_site
