// The website API as data: config, every call's request, answers, the relay messages (ports of the pure tests of
// platform/native_platform.rs).
#include "retreat_engine_site/platform_api.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <variant>

#include "retreat_engine_site/relay_messages.hpp"

namespace retreat::engine_site {
namespace {

using engine_api::NetIdentityVerdict;

TEST(PlatformConfigTest, NeedsAUrlAndAKey) {
    const auto none = platform_config_from(std::nullopt, "rsk_1");
    ASSERT_TRUE(none.has_value());
    EXPECT_FALSE(none->has_value());
    const auto linked = platform_config_from(" https://site.example/ ", " rsk_1 ");
    ASSERT_TRUE(linked.has_value() && linked->has_value());
    const PlatformConfig config = linked.value_or(std::nullopt).value_or(PlatformConfig{});
    EXPECT_EQ(config.base_url, "https://site.example");
    EXPECT_EQ(config.server_key, "rsk_1");
    EXPECT_FALSE(platform_config_from("https://site.example", std::nullopt).has_value());
    EXPECT_FALSE(platform_config_from("site.example", "rsk_1").has_value());
    EXPECT_FALSE(platform_config_from("http://site.example", "rsk_1").has_value());
    EXPECT_FALSE(platform_config_from("http://127.0.0.1.example:80", "rsk_1").has_value());
    EXPECT_FALSE(platform_config_from("http://localhost@site.example", "rsk_1").has_value());
    for (const char* local : {"http://127.0.0.1:8080", "http://localhost", "http://[::1]:8080"}) {
        EXPECT_TRUE(platform_config_from(local, "rsk_1").has_value()) << local;
    }
}

TEST(PlatformRequestTest, EveryCallHasItsEndpoint) {
    const PlatformRequest grant = request_of(engine_api::GrantItem{
        .player_id = "p_1", .type_key = "sword", .idempotency_key = "k", .attributes = R"({"a":1})"});
    EXPECT_EQ(grant.path, "/api/v1/game/items/grant");
    EXPECT_EQ(grant.body, R"({"attributes":{"a":1},"idempotency_key":"k","player_id":"p_1","type_key":"sword"})");
    EXPECT_EQ(request_of(engine_api::DeclareItemTypes{.schema_version = 1, .types = {}}).path,
              "/api/v1/game/item-types");
    EXPECT_EQ(request_of(engine_api::ConsumeItem{.player_id = "p", .item_id = 2, .idempotency_key = "k"}).path,
              "/api/v1/game/items/consume");
    EXPECT_EQ(request_of(engine_api::DeclareBoards{.schema_version = 1, .boards = {}}).path, "/api/v1/game/boards");
    EXPECT_EQ(
        request_of(engine_api::ReportScore{.player_id = "p", .board_key = "b", .value = 3, .idempotency_key = "k"})
            .path,
        "/api/v1/game/scores");
    const PlatformRequest list = request_of(engine_api::ListItems{.player_id = "p 1&x"});
    EXPECT_EQ(list.method, HttpMethod::Get);
    EXPECT_EQ(list.path, "/api/v1/game/items?player=p%201%26x");
    EXPECT_EQ(verify_request("t", "run/connection-1").body, R"({"idempotency_key":"run/connection-1","token":"t"})");
}

TEST(PlatformAnswerTest, RefusalsAndDecisions) {
    EXPECT_TRUE(status_is_retryable(429));
    EXPECT_TRUE(status_is_retryable(503));
    EXPECT_FALSE(status_is_retryable(400));
    EXPECT_EQ(error_of(400, R"({"error":{"code":"token_used","message":"m"}})").code, "token_used");
    EXPECT_EQ(error_of(500, "oops").code, "http_500");
    const auto allow = decision_of_verify(R"({"result":"allow","player_id":"p_9"})");
    EXPECT_EQ(allow.verdict, NetIdentityVerdict::Allow);
    EXPECT_EQ(allow.player_id, "p_9");
    EXPECT_EQ(decision_of_verify(R"({"result":"allow"})").verdict, NetIdentityVerdict::Deny);
}

TEST(RelayMessageTest, ParsesTheSiteMessagesAndRefusesOthers) {
    const std::string id(32, 'a');
    const auto registered = parse_relay_message(R"({"type":"registered","server_id":")" + id + R"("})");
    ASSERT_TRUE(registered.has_value());
    EXPECT_EQ(std::get<RelayRegistered>(*registered).server_id, id);
    const auto offer = parse_relay_message(R"({"type":"offer","request_id":7,"sdp":"v=0","timeout_ms":500})");
    ASSERT_TRUE(offer.has_value());
    EXPECT_EQ(std::get<RelayOffer>(*offer).request_id, 7);
    EXPECT_EQ(std::get<RelayOffer>(*offer).timeout, std::chrono::milliseconds(500));
    EXPECT_FALSE(parse_relay_message("{}").has_value());
    EXPECT_FALSE(parse_relay_message("x").has_value());
    EXPECT_FALSE(parse_relay_message(R"({"type":"registered","server_id":"../x"})").has_value());
    EXPECT_EQ(relay_answer(7, "a"), R"({"request_id":7,"sdp":"a","type":"answer"})");
    EXPECT_EQ(relay_url("https://s.example", "n"), "wss://s.example/api/v1/game/relay?nonce=n");
}

TEST(RelayMessageTest, BackoffGrowsToTenSeconds) {
    EXPECT_EQ(relay_backoff(0, 1.0).count(), 1000);
    EXPECT_EQ(relay_backoff(2, 0.5).count(), 2000);
    EXPECT_EQ(relay_backoff(40, 1.0).count(), 10000);
}

}  // namespace
}  // namespace retreat::engine_site
