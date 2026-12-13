#include "retreat_engine_site/relay_messages.hpp"

#include <algorithm>
#include <format>
#include <nlohmann/json.hpp>

namespace retreat::engine_site {
namespace {

using Json = nlohmann::json;

std::string dump(const Json& json) {
    return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

}  // namespace

std::expected<RelayMessage, std::string> parse_relay_message(std::string_view text) {
    const Json value = Json::parse(text, nullptr, false);
    const auto bad = [&text] {
        return std::unexpected(std::format("unreadable relay message: {}", text.substr(0, 200)));
    };
    if (!value.is_object() || !value.contains("type") || !value["type"].is_string()) {
        return bad();
    }
    const auto& type = value["type"];
    if (type == "registered" && value.contains("server_id") && value["server_id"].is_string()) {
        std::string id = value["server_id"].get<std::string>();
        if (!is_relay_id(id)) {
            return bad();
        }
        return RelayRegistered{.server_id = std::move(id)};
    }
    if (type == "offer" && value.contains("request_id") && value["request_id"].is_number_integer() &&
        value.contains("sdp") && value["sdp"].is_string() && value.contains("timeout_ms") &&
        value["timeout_ms"].is_number_integer()) {
        return RelayOffer{.request_id = value["request_id"].get<std::int64_t>(),
                          .sdp = value["sdp"].get<std::string>(),
                          .timeout = std::chrono::milliseconds(value["timeout_ms"].get<std::int64_t>())};
    }
    return bad();
}

std::string relay_answer(std::int64_t request_id, std::string_view sdp) {
    return dump({{"type", "answer"}, {"request_id", request_id}, {"sdp", sdp}});
}

std::string relay_refusal(std::int64_t request_id, int status, std::string_view message) {
    return dump({{"type", "refuse"}, {"request_id", request_id}, {"status", status}, {"message", message}});
}

std::string relay_url(std::string_view base_url, std::string_view nonce) {
    // http -> ws, https -> wss.
    return std::format("ws{}/api/v1/game/relay?nonce={}", base_url.substr(4), nonce);
}

bool is_relay_id(std::string_view id) {
    return id.size() == 32 && std::ranges::all_of(id, [](char digit) {
               return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
           });
}

std::chrono::milliseconds relay_backoff(std::uint32_t failures, double jitter) {
    const std::int64_t ceiling = std::min<std::int64_t>(10000, 1000LL << std::min<std::uint32_t>(failures, 4));
    return std::chrono::milliseconds(static_cast<std::int64_t>(static_cast<double>(ceiling) * jitter));
}

}  // namespace retreat::engine_site
