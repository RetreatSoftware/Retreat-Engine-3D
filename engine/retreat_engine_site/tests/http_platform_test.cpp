// The HTTP adapter against a fake website on 127.0.0.1: the key, resends with the same body, refusals, a website that
// is down, the identity verify, and that submitting never waits.
#include "retreat_engine_site/http_platform.hpp"

#include <gtest/gtest.h>
#include <httplib.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace retreat::engine_site {
namespace {

using namespace std::chrono_literals;
using engine_api::NetIdentityVerdict;
using engine_api::PlatformReply;

class FakeSite {
public:
    FakeSite() {
        server_.Post("/api/v1/game/scores", [this](const httplib::Request& request, httplib::Response& response) {
            const std::scoped_lock lock(mutex_);
            bodies.push_back(request.body);
            authorization = request.get_header_value("Authorization");
            response.status = bodies.size() < 2 ? 503 : 200;
            response.set_content(R"({"ok":true})", "application/json");
        });
        server_.Get("/api/v1/game/items", [](const httplib::Request& request, httplib::Response& response) {
            if (request.get_param_value("player") == "down") {
                response.status = 503;  // a website that is up but cannot serve: resent, then unreachable
            }
            response.set_content(request.get_param_value("player"), "text/plain");
        });
        server_.Post("/api/v1/game/verify-token", [](const httplib::Request& request, httplib::Response& response) {
            if (request.body.find("good") != std::string::npos) {
                response.set_content(R"({"result":"allow","player_id":"p_1"})", "application/json");
            } else {
                response.status = 403;
                response.set_content(R"({"error":{"code":"token_expired","message":"old"}})", "application/json");
            }
        });
        port_ = server_.bind_to_any_port("127.0.0.1");
        thread_ = std::thread([this] { server_.listen_after_bind(); });
        server_.wait_until_ready();
    }
    FakeSite(const FakeSite&) = delete;
    FakeSite& operator=(const FakeSite&) = delete;
    FakeSite(FakeSite&&) = delete;
    FakeSite& operator=(FakeSite&&) = delete;
    ~FakeSite() {
        server_.stop();
        thread_.join();
    }

    [[nodiscard]] HttpPlatformConfig config() const {
        return {.platform = {.base_url = "http://127.0.0.1:" + std::to_string(port_), .server_key = "rsk_test"},
                .retry_delays = {10ms, 10ms},
                .quit_grace = 500ms};
    }

    std::mutex mutex_;
    std::vector<std::string> bodies;
    std::string authorization;

private:
    httplib::Server server_;
    int port_ = 0;
    std::thread thread_;
};

std::vector<PlatformReply> wait_replies(engine_api::PlatformBackend& backend) {
    for (int turn = 0; turn < 2000; ++turn) {
        std::vector<PlatformReply> replies = backend.take_replies();
        if (!replies.empty()) {
            return replies;
        }
        std::this_thread::sleep_for(1ms);
    }
    return {};
}

TEST(HttpPlatformTest, ResendsTheSameRequestAfterA503) {
    FakeSite site;
    const auto backend = make_http_platform(site.config());
    backend->submit(engine_api::ReportScore{.player_id = "p", .board_key = "b", .value = 1, .idempotency_key = "k"});
    const auto replies = wait_replies(*backend);
    ASSERT_EQ(replies.size(), 1U);
    EXPECT_FALSE(replies[0].error.has_value());
    EXPECT_EQ(replies[0].answer, R"({"ok":true})");
    const std::scoped_lock lock(site.mutex_);
    ASSERT_EQ(site.bodies.size(), 2U);
    EXPECT_EQ(site.bodies[0], site.bodies[1]);
    EXPECT_EQ(site.authorization, "Bearer rsk_test");
}

TEST(HttpPlatformTest, AListingIsAGet) {
    const FakeSite site;
    const auto backend = make_http_platform(site.config());
    backend->submit(engine_api::ListItems{.player_id = "p 1"});
    const auto replies = wait_replies(*backend);
    ASSERT_EQ(replies.size(), 1U);
    EXPECT_EQ(replies[0].answer, "p 1");
}

// A website that answers 503 for ever behaves as one that is down. (A closed port took 2 s per attempt to be refused
// on Windows, so the refused-connection path of send_http has no fast test: it ends in the same `unreachable` error.)
TEST(HttpPlatformTest, AWebsiteThatIsDownFailsTheCallWithoutBlockingTheCaller) {
    const FakeSite site;
    HttpPlatformConfig config = site.config();
    config.retry_delays = {10ms};
    const auto backend = make_http_platform(config);
    const auto before = std::chrono::steady_clock::now();
    backend->submit(engine_api::ListItems{.player_id = "down"});
    EXPECT_LT(std::chrono::steady_clock::now() - before, 100ms);
    const auto replies = wait_replies(*backend);
    ASSERT_EQ(replies.size(), 1U);
    ASSERT_TRUE(replies[0].error.has_value());
    EXPECT_EQ(replies[0].error.value_or(engine_api::PlatformError{}).code, error_unreachable);
}

TEST(HttpVerifierTest, AllowsAndDeniesWithTheCode) {
    const FakeSite site;
    const auto verifier = make_http_verifier(site.config());
    verifier->submit(1, "good", "run/connection-1");
    verifier->submit(2, "old", "run/connection-2");
    std::optional<engine_api::NetIdentityDecision> first;
    std::optional<engine_api::NetIdentityDecision> second;
    for (int turn = 0; turn < 2000 && !(first && second); ++turn) {
        if (!first) {
            first = verifier->take(1);
        }
        if (!second) {
            second = verifier->take(2);
        }
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(first && second);
    const engine_api::NetIdentityDecision allowed = first.value_or(engine_api::NetIdentityDecision{});
    const engine_api::NetIdentityDecision denied = second.value_or(engine_api::NetIdentityDecision{});
    EXPECT_EQ(allowed.player_id, "p_1");
    EXPECT_EQ(denied.verdict, NetIdentityVerdict::Deny);
    EXPECT_NE(denied.reason.find("token_expired"), std::string::npos);
}

}  // namespace
}  // namespace retreat::engine_site
