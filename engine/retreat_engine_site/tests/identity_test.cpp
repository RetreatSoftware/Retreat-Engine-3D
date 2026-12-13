// The identity check without a network: pending, single-use tokens, resuming a connection, the cap, cancelling.
#include "retreat_engine_site/identity.hpp"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace retreat::engine_site {
namespace {

using engine_api::NetIdentityDecision;
using engine_api::NetIdentityRequest;
using engine_api::NetIdentityVerdict;

class FakeVerifier final : public TokenVerifier {
public:
    void submit(std::uint32_t connection_id, std::string token, std::string idempotency_key) override {
        submitted.push_back(token + " " + idempotency_key);
        waiting.insert(connection_id);
    }
    std::optional<NetIdentityDecision> take(std::uint32_t connection_id) override {
        const auto found = answers.find(connection_id);
        if (found == answers.end()) {
            return std::nullopt;
        }
        NetIdentityDecision decision = found->second;
        answers.erase(found);
        return decision;
    }
    void cancel(std::uint32_t connection_id) override {
        waiting.erase(connection_id);
    }

    std::vector<std::string> submitted;
    std::set<std::uint32_t> waiting;
    std::map<std::uint32_t, NetIdentityDecision> answers;
};

NetIdentityRequest hello(std::uint32_t connection, std::optional<std::string> token,
                         std::optional<std::uint32_t> resume_of = std::nullopt, std::uint64_t nonce = 7) {
    return {.connection_id = connection, .token = std::move(token), .resume_of = resume_of, .nonce = nonce};
}

struct IdentityTest : ::testing::Test {
    std::shared_ptr<FakeVerifier> verifier = std::make_shared<FakeVerifier>();
    PlatformIdentityCheck check{verifier, "run-1"};
};

TEST_F(IdentityTest, IsPendingWhileTheAnswerIsOutAndVerifiesOnce) {
    EXPECT_EQ(check.check(hello(1, "t")).verdict, NetIdentityVerdict::Pending);
    EXPECT_EQ(check.check(hello(1, "t")).verdict, NetIdentityVerdict::Pending);
    EXPECT_EQ(verifier->submitted, std::vector<std::string>{"t run-1/connection-1"});
    verifier->answers.emplace(1, NetIdentityDecision::allow("p_1"));
    EXPECT_EQ(check.check(hello(1, "t")).player_id, "p_1");
}

TEST_F(IdentityTest, AnAcceptedTokenIsOnlyForTheClientThatResumes) {
    static_cast<void>(check.check(hello(1, "t")));
    verifier->answers.emplace(1, NetIdentityDecision::allow("p_1"));
    static_cast<void>(check.check(hello(1, "t")));
    EXPECT_EQ(check.check(hello(2, "t")).verdict, NetIdentityVerdict::Deny);
    EXPECT_EQ(check.check(hello(3, "t", 99)).verdict, NetIdentityVerdict::Deny);
    EXPECT_EQ(check.check(hello(6, "t", 1, 8)).verdict, NetIdentityVerdict::Deny);  // another client
    EXPECT_EQ(check.check(hello(4, "t", 1)).player_id, "p_1");
    EXPECT_EQ(check.check(hello(5, "t", 4)).player_id, "p_1");  // a second reconnect
    EXPECT_EQ(verifier->submitted.size(), 1U);
}

TEST_F(IdentityTest, AHelloWithoutATokenIsDenied) {
    EXPECT_EQ(check.check(hello(1, std::nullopt)).verdict, NetIdentityVerdict::Deny);
    EXPECT_EQ(check.check(hello(2, "")).verdict, NetIdentityVerdict::Deny);
    EXPECT_TRUE(verifier->submitted.empty());
}

TEST_F(IdentityTest, VerifiesAreCappedAndAGoneConnectionIsCancelled) {
    for (std::uint32_t id = 1; id <= max_verifies_in_flight + 1; ++id) {
        EXPECT_EQ(check.check(hello(id, "t" + std::to_string(id))).verdict, NetIdentityVerdict::Pending);
    }
    EXPECT_EQ(verifier->submitted.size(), max_verifies_in_flight);
    check.forget(1);
    EXPECT_FALSE(verifier->waiting.contains(1));
    static_cast<void>(check.check(hello(33, "t33")));
    EXPECT_EQ(verifier->submitted.size(), max_verifies_in_flight + 1);
}

}  // namespace
}  // namespace retreat::engine_site
