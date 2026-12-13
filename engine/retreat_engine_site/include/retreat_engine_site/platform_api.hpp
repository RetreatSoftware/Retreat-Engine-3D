// The website's game server API as data (port of the pure half of platform/native_platform.rs): where the platform is,
// the HTTP request of each call, what an answer means. No sockets here.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/platform_link.hpp"

namespace retreat::engine_site {

// The website's address (environment variable of a server process).
inline constexpr const char* platform_url_variable = "RETREAT_PLATFORM_URL";
// The game's server key (environment variable of a server process; never committed).
inline constexpr const char* platform_key_variable = "RETREAT_PLATFORM_KEY";
// Error code of a request that never got an answer after every retry.
inline constexpr std::string_view error_unreachable = "platform_unreachable";

struct PlatformConfig {
    std::string base_url;  // without a trailing `/`
    std::string server_key;
    [[nodiscard]] bool operator==(const PlatformConfig&) const = default;
};

// From the two variables' values: no config without a URL; an error when the URL is set and malformed or the key is
// missing.
[[nodiscard]] std::expected<std::optional<PlatformConfig>, std::string> platform_config_from(
    std::optional<std::string_view> url, std::optional<std::string_view> key);
// The same from this process's environment.
[[nodiscard]] std::expected<std::optional<PlatformConfig>, std::string> platform_config_from_env();

enum class HttpMethod : std::uint8_t { Get, Post };

struct PlatformRequest {
    HttpMethod method = HttpMethod::Post;
    std::string path;  // and query, appended to the platform URL
    std::string body;  // JSON of a POST
    [[nodiscard]] bool operator==(const PlatformRequest&) const = default;
};

[[nodiscard]] PlatformRequest request_of(const engine_api::PlatformCall& call);
[[nodiscard]] PlatformRequest verify_request(std::string_view token, std::string_view idempotency_key);
// Percent-encodes a query value (everything but unreserved characters).
[[nodiscard]] std::string query_escape(std::string_view value);
// Whether the same request is worth sending again (429, 5xx).
[[nodiscard]] bool status_is_retryable(long status);
// The platform's refusal in an error answer (`{"error": {"code", "message"}}`); without one, `http_<status>`.
[[nodiscard]] engine_api::PlatformError error_of(long status, std::string_view body);
// A refusal for the log, saying what to do when the server's own key is the problem.
[[nodiscard]] std::string describe_refusal(const engine_api::PlatformError& error);
// The identity decision of a successful verify-token answer.
[[nodiscard]] engine_api::NetIdentityDecision decision_of_verify(std::string_view answer);

}  // namespace retreat::engine_site
