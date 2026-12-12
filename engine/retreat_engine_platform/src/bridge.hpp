// What the host needs from the browser bridge (`window.__retreat`, web/index_cpp.html). Both targets provide it
// (src/native.cpp: no bridge, nothing ever arrives; src/web.cpp: the page's JavaScript), so host.cpp has no
// target-specific code.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace retreat::engine_platform {

// One `__retreat.command(line)` call waiting to run.
struct BridgeRequest {
    std::uint32_t id = 0;
    std::string line;
};

// The oldest waiting request, if any.
[[nodiscard]] std::optional<BridgeRequest> bridge_take_request();
// Settles the promise of request `id`: resolved with "ok", or rejected with `text`.
void bridge_reply(std::uint32_t id, bool ok, std::string_view text);
// The script status the page shows through `__retreat.status()` (script_status_json). Called when it changes.
void bridge_publish_status(std::string_view json);

}  // namespace retreat::engine_platform
