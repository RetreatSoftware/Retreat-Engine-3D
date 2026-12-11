// Spike web client: the same load and measurements as the native one, on the browser's own
// RTCPeerConnection through EM_JS. No pthreads: events are queued by JavaScript and polled each tick.
// Options come from the page's query: server (origin for POST /rtc), seconds, rate, state, control, end.
#include <emscripten.h>
#include <emscripten/html5.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "message.hpp"

// clang-format off
EM_JS(void, js_connect, (), {
    const net = (globalThis.__spike = { queue: [], status: 0, error: "" });
    const server = new URLSearchParams(location.search).get("server") || location.origin;
    const peer = new RTCPeerConnection();
    const channels = [
        peer.createDataChannel("state", { ordered: false, maxPacketLifeTime: 100 }),
        peer.createDataChannel("control"),
    ];
    const started = performance.now();
    const step = (what) => console.log("spike-setup " + what + " " + Math.round(performance.now() - started));
    peer.oniceconnectionstatechange = () => step("ice " + peer.iceConnectionState);
    peer.onconnectionstatechange = () => step("connection " + peer.connectionState);
    net.peer = peer;
    net.channels = channels;
    channels.forEach((channel, index) => {
        channel.binaryType = "arraybuffer";
        channel.onmessage = (event) => net.queue.push([index, new Uint8Array(event.data), performance.now()]);
        channel.onclose = () => (net.status = 2);
    });
    channels[1].onopen = () => { step("channel open"); net.status = 1; };
    (async () => {
        await peer.setLocalDescription(await peer.createOffer());
        const response = await fetch(server + "/rtc", { method: "POST", body: peer.localDescription.sdp });
        const answer = await response.text();
        step("answer received");
        await peer.setRemoteDescription({ type: "answer", sdp: answer });
    })().catch((error) => {
        net.error = String(error);
        net.status = 2;
    });
});

EM_JS(int, js_status, (), { return globalThis.__spike.status; });
EM_JS(void, js_print_error, (), { console.log("spike error: " + globalThis.__spike.error); });
EM_JS(void, js_send, (int channel, const void* data, int size), {
    const target = globalThis.__spike.channels[channel];
    if (target.readyState === "open") target.send(HEAPU8.slice(data, data + size));
});
// Copies the oldest queued message into `out`; returns its channel, or -1 when none waits.
EM_JS(int, js_poll, (void* out, int capacity, int* size, double* at), {
    const item = globalThis.__spike.queue.shift();
    if (!item) return -1;
    const [channel, bytes, time] = item;
    const length = Math.min(bytes.length, capacity);
    HEAPU8.set(bytes.subarray(0, length), out);
    HEAP32[size >> 2] = length;
    HEAPF64[at >> 3] = time;
    return channel;
});
EM_JS(void, js_close, (), { globalThis.__spike.peer.close(); });
EM_JS(int, js_option, (const char* name, int fallback), {
    const value = new URLSearchParams(location.search).get(UTF8ToString(name));
    return value === null ? fallback : Number(value);
});
EM_JS(void, js_done, (), { globalThis.__spikeDone = true; });
// clang-format on

namespace {

struct Run {
    spike::ChannelStats stats[2];
    std::vector<std::byte> buffer = std::vector<std::byte>(65536);
    double started_ms = 0;
    double setup_started_ms = 0;
    std::uint32_t next_tick = 0;
    int rate = 64;
    int seconds = 10;
    int sizes[2] = {1100, 1100};
};

Run run;

void print(const char* name, spike::ChannelStats& stats) {
    const double lost = stats.sent > 0 ? 100.0 * (stats.sent - stats.received) / stats.sent : 0;
    std::printf("%s sent=%u received=%u lost=%.2f%% out_of_order=%u rtt_ms p50=%.1f p95=%.1f p99=%.1f max=%.1f\n", name,
                stats.sent, stats.received, lost, stats.out_of_order, stats.percentile(0.5), stats.percentile(0.95),
                stats.percentile(0.99), stats.percentile(1.0));
}

void step() {
    const int status = js_status();
    const double now = emscripten_get_now();
    if (status == 2 && run.started_ms == 0) {
        js_print_error();
        js_done();
        emscripten_cancel_main_loop();
        return;
    }
    if (status == 0) {
        return;
    }
    if (run.started_ms == 0) {
        run.started_ms = now;
        std::printf("connected; setup_ms=%.0f\n", now - run.setup_started_ms);
    }
    int size = 0;
    double at = 0;
    for (int channel = js_poll(run.buffer.data(), static_cast<int>(run.buffer.size()), &size, &at); channel >= 0;
         channel = js_poll(run.buffer.data(), static_cast<int>(run.buffer.size()), &size, &at)) {
        run.stats[channel].receive(run.buffer.data(), static_cast<std::size_t>(size), at);
    }
    const auto total = static_cast<std::uint32_t>(run.rate * run.seconds);
    // Timers are coarse: send every tick that has come due.
    while (run.next_tick < total && run.started_ms + 1000.0 * run.next_tick / run.rate <= now) {
        for (int channel = 0; channel < 2; ++channel) {
            const auto message =
                spike::make_message(run.next_tick, emscripten_get_now(), static_cast<std::size_t>(run.sizes[channel]));
            js_send(channel, message.data(), static_cast<int>(message.size()));
            ++run.stats[channel].sent;
        }
        ++run.next_tick;
    }
    if (now > run.started_ms + 1000.0 * run.seconds + 3000) {
        print("state  ", run.stats[0]);
        print("control", run.stats[1]);
        js_close();
        js_done();
        emscripten_cancel_main_loop();
    }
}

}  // namespace

int main() {
    run.rate = js_option("rate", 64);
    run.seconds = js_option("seconds", 10);
    run.sizes[0] = js_option("state", 1100);
    run.sizes[1] = js_option("control", 1100);
    run.setup_started_ms = emscripten_get_now();
    js_connect();
    emscripten_set_main_loop(step, 250, false);
    return 0;
}
