// The web probe (the page probe/index.html): one load client on the browser's RTCPeerConnection. Options come from
// the page's query: server (signaling origin, default the page's), seconds, rate, size, reliable_rate,
// reliable_size.
#include <emscripten.h>
#include <emscripten/html5.h>

#include <array>
#include <cstdio>
#include <memory>
#include <print>
#include <string>

#include "load.hpp"
#include "retreat_engine_net/webrtc_client.hpp"

// clang-format off
EM_JS_DEPS(retreat_engine_net_probe_js, "$stringToUTF8,$UTF8ToString");
EM_JS(void, js_probe_server, (char* out, int capacity), {
    stringToUTF8(new URLSearchParams(location.search).get("server") ?? "", out, capacity);
});
EM_JS(int, js_probe_option, (const char* name, int fallback), {
    const value = new URLSearchParams(location.search).get(UTF8ToString(name));
    return value === null ? fallback : Number(value);
});
EM_JS(void, js_probe_done, (), { globalThis.__probeDone = true; });
// clang-format on

namespace {

using retreat::engine_net_probe::LoadClient;

std::unique_ptr<LoadClient>& probe() {
    static std::unique_ptr<LoadClient> instance;
    return instance;
}

void frame() {
    LoadClient& client = *probe();
    if (client.step(emscripten_get_now())) {
        return;
    }
    for (const std::string& line : client.report()) {
        std::println("{}", line);
    }
    std::fflush(stdout);
    client.close();
    js_probe_done();
    emscripten_cancel_main_loop();
}

}  // namespace

int main() {
    retreat::engine_net_probe::LoadConfig config;
    config.seconds = js_probe_option("seconds", config.seconds);
    config.rate = js_probe_option("rate", config.rate);
    config.size = static_cast<std::size_t>(js_probe_option("size", static_cast<int>(config.size)));
    config.reliable_rate = js_probe_option("reliable_rate", config.reliable_rate);
    config.reliable_size =
        static_cast<std::size_t>(js_probe_option("reliable_size", static_cast<int>(config.reliable_size)));
    retreat::engine_net::WebRtcClientConfig client_config;
    std::array<char, 512> server{};
    js_probe_server(server.data(), static_cast<int>(server.size()));
    client_config.signaling_url = server.data();
    probe() = std::make_unique<LoadClient>(config, retreat::engine_net::connect_webrtc(client_config));
    emscripten_set_main_loop(&frame, 250, false);
    return 0;
}
