// One blocking HTTP(S) request with the server key (libcurl, Windows certificate store). Only ever called on a worker
// thread, never on the simulation thread.
#pragma once

#include <atomic>
#include <expected>
#include <string>

#include "retreat_engine_site/platform_api.hpp"

namespace retreat::engine_site {

struct HttpAnswer {
    long status = 0;
    std::string body;
};

// The error is why no answer came. `cancel` set from another thread ends a request in progress.
[[nodiscard]] std::expected<HttpAnswer, std::string> send_http(const PlatformConfig& config,
                                                               const PlatformRequest& request,
                                                               const std::atomic<bool>& cancel);

// Initialises libcurl once for the process; safe from any thread.
void init_curl();

}  // namespace retreat::engine_site
