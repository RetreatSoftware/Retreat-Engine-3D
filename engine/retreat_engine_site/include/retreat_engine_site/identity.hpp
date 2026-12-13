// The server's identity check against the platform: Pending while a worker verifies the play token, then the
// platform's player id. Play tokens are single use and a reconnecting client sends the same one, so an accepted token
// is remembered with the connections it was accepted on, and accepted again only from a client that says it resumes
// one of them (Hello::resume_of) and has the same secret nonce (connection ids are guessable). One verify per
// connection, as the Rust build.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "retreat_engine_api/net.hpp"

namespace retreat::engine_site {

// Verifies tokens off the simulation thread.
class TokenVerifier {
public:
    TokenVerifier() = default;
    TokenVerifier(const TokenVerifier&) = delete;
    TokenVerifier& operator=(const TokenVerifier&) = delete;
    TokenVerifier(TokenVerifier&&) = delete;
    TokenVerifier& operator=(TokenVerifier&&) = delete;
    virtual ~TokenVerifier() = default;

    virtual void submit(std::uint32_t connection_id, std::string token, std::string idempotency_key) = 0;
    // The decision for a submitted connection once it is there (handed over once).
    [[nodiscard]] virtual std::optional<engine_api::NetIdentityDecision> take(std::uint32_t connection_id) = 0;
    // Nobody will take this connection's decision.
    virtual void cancel(std::uint32_t connection_id) = 0;
};

// Verifies in flight at once: a flood of junk tokens waits here instead of using up the game's verify rate.
inline constexpr std::size_t max_verifies_in_flight = 32;
// Accepted tokens remembered for reconnects (oldest forgotten first).
inline constexpr std::size_t max_remembered_tokens = 4096;

class PlatformIdentityCheck final : public engine_api::NetIdentityCheck {
public:
    PlatformIdentityCheck(std::shared_ptr<TokenVerifier> verifier, std::string run_id)
        : verifier_(std::move(verifier)), run_id_(std::move(run_id)) {}

    [[nodiscard]] engine_api::NetIdentityDecision check(const engine_api::NetIdentityRequest& request) override;
    void forget(std::uint32_t connection_id) override;

private:
    struct Accepted {
        std::string player_id;
        std::uint64_t nonce = 0;
        std::set<std::uint32_t> connections;
    };

    void remember(const std::string& token, const std::string& player_id,
                  const engine_api::NetIdentityRequest& request);

    std::shared_ptr<TokenVerifier> verifier_;
    std::string run_id_;
    std::map<std::uint32_t, std::string> in_flight_;  // connection -> the token being verified
    std::map<std::string, Accepted, std::less<>> accepted_;
    std::deque<std::string> accepted_order_;
};

}  // namespace retreat::engine_site
