// A browser is only ever a client; it signals over the page's own origin unless `connect` names one.
#include "client_network.hpp"
#include "network.hpp"

namespace retreat::engine_platform {

std::expected<void, std::string> install_network(engine_api::App& app, const engine_core::LaunchOptions& options) {
    if (options.net.mode == engine_core::NetLaunch::Mode::Client) {
        if (options.net.cert_hash) {
            return std::unexpected(
                std::string("cert_hash belongs to the Rust build's WebTransport; the C++ server is "
                            "plain http (leave it out)"));
        }
        install_webrtc_client(app, options);
    }
    return {};
}

}  // namespace retreat::engine_platform
