#include "retreat_engine_site/identity.hpp"

#include <format>

namespace retreat::engine_site {

using engine_api::NetIdentityDecision;
using engine_api::NetIdentityRequest;
using engine_api::NetIdentityVerdict;

NetIdentityDecision PlatformIdentityCheck::check(const NetIdentityRequest& request) {
    const std::uint32_t id = request.connection_id;
    if (const auto waiting = in_flight_.find(id); waiting != in_flight_.end()) {
        std::optional<NetIdentityDecision> decision = verifier_->take(id);
        if (!decision) {
            return NetIdentityDecision::pending();
        }
        if (decision->verdict == NetIdentityVerdict::Allow) {
            remember(waiting->second, decision->player_id, request);
        }
        in_flight_.erase(waiting);
        return *decision;
    }
    if (!request.token || request.token->empty()) {
        return NetIdentityDecision::deny("no play token in the hello (open the game with Play on the website)");
    }
    if (const auto known = accepted_.find(*request.token); known != accepted_.end()) {
        if (request.resume_of && request.nonce == known->second.nonce &&
            known->second.connections.contains(*request.resume_of)) {
            known->second.connections.insert(id);
            return NetIdentityDecision::allow(known->second.player_id);
        }
        return NetIdentityDecision::deny("token_used: this play token was already used (press Play again)");
    }
    if (in_flight_.size() >= max_verifies_in_flight) {
        return NetIdentityDecision::pending();
    }
    in_flight_.emplace(id, *request.token);
    verifier_->submit(id, *request.token, std::format("{}/connection-{}", run_id_, id));
    return NetIdentityDecision::pending();
}

void PlatformIdentityCheck::forget(std::uint32_t connection_id) {
    if (in_flight_.erase(connection_id) != 0) {
        verifier_->cancel(connection_id);
    }
}

void PlatformIdentityCheck::remember(const std::string& token, const std::string& player_id,
                                     const NetIdentityRequest& request) {
    accepted_[token] = Accepted{.player_id = player_id, .nonce = request.nonce, .connections = {request.connection_id}};
    accepted_order_.push_back(token);
    while (accepted_order_.size() > max_remembered_tokens) {
        accepted_.erase(accepted_order_.front());
        accepted_order_.pop_front();
    }
}

}  // namespace retreat::engine_site
