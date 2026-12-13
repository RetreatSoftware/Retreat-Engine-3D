// The platform over HTTP: PlatformLink's backend and the identity check's verifier. Calls and verifies each have
// their own worker thread, so a grant being retried never delays a join. A request that could not be sent, or got 429
// or 5xx, is sent again with the SAME idempotency key after each delay, so a lost answer never grants twice.
#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/platform_link.hpp"
#include "retreat_engine_site/identity.hpp"
#include "retreat_engine_site/platform_api.hpp"

namespace retreat::engine_site {

struct HttpPlatformConfig {
    PlatformConfig platform;
    // Waits before each resend.
    std::vector<std::chrono::milliseconds> retry_delays{
        std::chrono::milliseconds(500), std::chrono::milliseconds(1000), std::chrono::milliseconds(2000),
        std::chrono::milliseconds(4000), std::chrono::milliseconds(8000)};
    // How long destruction may still spend sending queued calls (a grant made right before quitting).
    std::chrono::milliseconds quit_grace{3000};
};

[[nodiscard]] std::unique_ptr<engine_api::PlatformBackend> make_http_platform(HttpPlatformConfig config);
[[nodiscard]] std::shared_ptr<TokenVerifier> make_http_verifier(HttpPlatformConfig config);

// A run id that differs on every start.
[[nodiscard]] std::string new_run_id();

// Links a server app to the platform: the HTTP PlatformLink and the platform identity check (replacing a game's own
// check). Prints one line. Needs add_platform_contract and add_net_contract.
void install_platform(engine_api::App& app, const PlatformConfig& config);

}  // namespace retreat::engine_site
