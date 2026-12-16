#include "retreat_engine_site/platform_api.hpp"

#include <cstdlib>
#include <format>
#include <memory>
#include <nlohmann/json.hpp>
#include <variant>

namespace retreat::engine_site {
namespace {

using Json = nlohmann::json;
using namespace engine_api;

std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string first_chars(std::string_view text) {
    return std::string(text.substr(0, 200));
}

// Refused bytes become U+FFFD instead of throwing: a module's text must not end the server.
std::string dump(const Json& json) {
    return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

PlatformRequest post(std::string path, const Json& body) {
    return {.method = HttpMethod::Post, .path = std::move(path), .body = dump(body)};
}

struct RequestOf {
    PlatformRequest operator()(const DeclareItemTypes& call) const {
        Json types = Json::array();
        for (const PlatformItemType& type : call.types) {
            types.push_back({{"type_key", type.type_key}, {"name", type.name}, {"tradable", type.tradable}});
        }
        return post("/api/v1/game/item-types", {{"schema_version", call.schema_version}, {"types", std::move(types)}});
    }
    PlatformRequest operator()(const GrantItem& call) const {
        Json body{
            {"player_id", call.player_id}, {"type_key", call.type_key}, {"idempotency_key", call.idempotency_key}};
        if (call.attributes) {
            // Not JSON: sent as a string, so the platform refuses it with its own message.
            Json parsed = Json::parse(*call.attributes, nullptr, false);
            body["attributes"] = parsed.is_discarded() ? Json(*call.attributes) : std::move(parsed);
        }
        return post("/api/v1/game/items/grant", body);
    }
    PlatformRequest operator()(const ConsumeItem& call) const {
        return post(
            "/api/v1/game/items/consume",
            {{"player_id", call.player_id}, {"item_id", call.item_id}, {"idempotency_key", call.idempotency_key}});
    }
    PlatformRequest operator()(const ListItems& call) const {
        return {
            .method = HttpMethod::Get, .path = "/api/v1/game/items?player=" + query_escape(call.player_id), .body = {}};
    }
    PlatformRequest operator()(const DeclareBoards& call) const {
        Json boards = Json::array();
        for (const PlatformBoard& board : call.boards) {
            boards.push_back(
                {{"board_key", board.board_key},
                 {"name", board.name},
                 {"order", board.order == PlatformBoardOrder::HigherIsBetter ? "higher_is_better" : "lower_is_better"},
                 {"scope", board.scope == PlatformBoardScope::AllTime ? "all_time" : "weekly"},
                 {"min_value", board.min_value},
                 {"max_value", board.max_value}});
        }
        return post("/api/v1/game/boards", {{"schema_version", call.schema_version}, {"boards", std::move(boards)}});
    }
    PlatformRequest operator()(const ReportScore& call) const {
        return post("/api/v1/game/scores", {{"player_id", call.player_id},
                                            {"board_key", call.board_key},
                                            {"value", call.value},
                                            {"idempotency_key", call.idempotency_key}});
    }
};

std::optional<std::string> environment(const char* name) {
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return std::nullopt;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-no-malloc): _dupenv_s hands over a malloc'd string
    const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
    return std::string(owned.get());
}

// `address` is what follows the scheme: host, optional port, optional path.
[[nodiscard]] bool is_loopback(std::string_view address) {
    std::string_view host = address.substr(0, address.find('/'));
    const std::size_t end = host.starts_with('[') ? host.find(']') + 1 : host.find(':');
    host = host.substr(0, end);
    return host == "localhost" || host == "127.0.0.1" || host == "[::1]";
}

}  // namespace

std::expected<std::optional<PlatformConfig>, std::string> platform_config_from(std::optional<std::string_view> url,
                                                                               std::optional<std::string_view> key) {
    std::string_view base = url ? trimmed(*url) : std::string_view{};
    if (base.empty()) {
        return std::nullopt;
    }
    while (base.ends_with('/')) {
        base.remove_suffix(1);
    }
    if (!base.starts_with("http://") && !base.starts_with("https://")) {
        return std::unexpected(
            std::format("{} must start with http:// or https://, got `{}`", platform_url_variable, base));
    }
    if (base.starts_with("http://") && !is_loopback(base.substr(std::string_view("http://").size()))) {
        return std::unexpected(std::format(
            "{} must use https:// (plain http:// only for this computer: localhost, 127.0.0.1 or [::1]), because it "
            "carries the server key and play tokens; got `{}`",
            platform_url_variable, base));
    }
    const std::string_view server_key = key ? trimmed(*key) : std::string_view{};
    if (server_key.empty()) {
        return std::unexpected(
            std::format("{} is set but {} is not: set it to the game's server key (`retreat_site owner "
                        "site.owner.server_key_create <game slug>` prints one)",
                        platform_url_variable, platform_key_variable));
    }
    return PlatformConfig{.base_url = std::string(base), .server_key = std::string(server_key)};
}

std::expected<std::optional<PlatformConfig>, std::string> platform_config_from_env() {
    const std::optional<std::string> url = environment(platform_url_variable);
    const std::optional<std::string> key = environment(platform_key_variable);
    return platform_config_from(url, key);
}

PlatformRequest request_of(const PlatformCall& call) {
    return std::visit(RequestOf{}, call);
}

PlatformRequest verify_request(std::string_view token, std::string_view idempotency_key) {
    return post("/api/v1/game/verify-token", {{"token", token}, {"idempotency_key", idempotency_key}});
}

std::string query_escape(std::string_view value) {
    constexpr std::string_view unreserved = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    std::string out;
    for (const char byte : value) {
        if (unreserved.find(byte) != std::string_view::npos) {
            out += byte;
        } else {
            out += std::format("%{:02X}", static_cast<unsigned>(static_cast<unsigned char>(byte)));
        }
    }
    return out;
}

bool status_is_retryable(long status) {
    return status == 429 || status >= 500;
}

PlatformError error_of(long status, std::string_view body) {
    const Json value = Json::parse(body, nullptr, false);
    if (value.is_object() && value.contains("error") && value["error"].is_object()) {
        const Json& error = value["error"];
        if (error.contains("code") && error["code"].is_string()) {
            const bool has_message = error.contains("message") && error["message"].is_string();
            return {.code = error["code"].get<std::string>(),
                    .message = has_message ? error["message"].get<std::string>() : std::string{}};
        }
    }
    return {.code = std::format("http_{}", status),
            .message = std::format("the platform answered HTTP {}: {}", status, first_chars(body))};
}

std::string describe_refusal(const PlatformError& error) {
    std::string text = error.code + ": " + error.message;
    if (error.code.starts_with("server_key_")) {
        text += std::format(
            " (this server's key was refused: make a new one with `retreat_site owner site.owner.server_key_create "
            "<game slug>` and restart with {})",
            platform_key_variable);
    }
    return text;
}

NetIdentityDecision decision_of_verify(std::string_view answer) {
    const Json value = Json::parse(answer, nullptr, false);
    if (value.is_object() && value.contains("result") && value["result"] == "allow" && value.contains("player_id") &&
        value["player_id"].is_string()) {
        std::string player = value["player_id"].get<std::string>();
        if (!player.empty()) {
            return NetIdentityDecision::allow(std::move(player));
        }
    }
    return NetIdentityDecision::deny("verify-token answered without a player id: " + first_chars(answer));
}

}  // namespace retreat::engine_site
