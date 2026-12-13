// The browser's client: its own RTCPeerConnection through EM_JS (the net library's web platform file; the native
// client is webrtc_client.cpp). No threads: JavaScript queues what arrives and `poll` takes it. Heartbeats also go
// out from a JavaScript timer, which runs while a hidden tab draws no frames.
#include <emscripten.h>

#include <array>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "retreat_engine_net/webrtc_client.hpp"

// clang-format off
EM_JS_DEPS(retreat_engine_net_js, "$stringToUTF8,$UTF8ToString");
EM_JS(int, js_rtc_open, (const char* url, const char* unreliable_label, const char* reliable_label, int heartbeat_ms, int handshake_ms), {
    if (!globalThis.__retreatRtc) globalThis.__retreatRtc = { next: 1, links: new Map() };
    const rtc = globalThis.__retreatRtc;
    const handle = rtc.next++;
    const link = { state: 0, reason: "", code: 0, queue: [], unreliable: 0, heard: performance.now(), sent: performance.now(), channels: [], opened: 0 };
    rtc.links.set(handle, link);
    link.end = (code, reason) => {
        if (link.state !== 2) { link.state = 2; link.code = code; link.reason = reason; }
    };
    if (typeof RTCPeerConnection === "undefined") {
        link.end(2, "this environment has no RTCPeerConnection");
        return handle;
    }
    const peer = new RTCPeerConnection();
    link.peer = peer;
    const labels = [UTF8ToString(unreliable_label), UTF8ToString(reliable_label)];
    link.channels = [
        peer.createDataChannel(labels[0], { ordered: false, maxPacketLifeTime: 100 }),
        peer.createDataChannel(labels[1]),
    ];
    link.channels.forEach((channel, index) => {
        channel.binaryType = "arraybuffer";
        channel.onopen = () => {
            link.heard = performance.now();
            if (++link.opened === 2 && link.state === 0) link.state = 1;
        };
        channel.onclose = () => link.end(0, "the other side closed the connection");
        channel.onmessage = (event) => {
            link.heard = performance.now();
            const bytes = new Uint8Array(event.data);
            // A hidden tab polls nothing: the oldest unreliable messages go, too many reliable ones end it.
            if (index === 0 && ++link.unreliable > 1024) {
                const oldest = link.queue.findIndex((item) => item[0] === 0);
                link.queue.splice(oldest, 1);
                link.unreliable -= 1;
            }
            link.queue.push([index, bytes]);
            if (link.queue.length - link.unreliable > 4096) link.end(3, "the reliable channel was flooded");
        };
    });
    // `disconnected` may recover; only `failed` and `closed` are final.
    peer.onconnectionstatechange = () => {
        if (peer.connectionState === "failed") link.end(2, "the connection failed");
        if (peer.connectionState === "closed") link.end(0, "the connection was closed");
    };
    link.timer = setInterval(() => {
        const channel = link.channels[0];
        if (link.state === 1 && channel.readyState === "open" && performance.now() - link.sent >= heartbeat_ms) {
            channel.send(new Uint8Array(1));
            link.sent = performance.now();
        }
    }, heartbeat_ms);
    const base = UTF8ToString(url);
    (async () => {
        await peer.setLocalDescription(await peer.createOffer());
        const offer = { method: "POST", headers: { "Content-Type": "application/sdp" }, body: peer.localDescription.sdp };
        // A busy or briefly unreachable server or website relay is asked again until the handshake times out.
        const deadline = performance.now() + handshake_ms;
        const later = [429, 502, 503, 504];
        let response;
        for (;;) {
            let failure = null;
            response = await fetch(base + "/rtc", offer).catch((error) => { failure = error; return null; });
            if (response && !later.includes(response.status)) break;
            const seconds = response ? Number(response.headers.get("Retry-After")) : 0;
            const wait = seconds > 0 ? seconds * 1000 : 500;
            if (link.stopped || performance.now() + wait >= deadline) {
                if (failure) throw failure;
                break;
            }
            await new Promise((done) => setTimeout(done, wait));
        }
        const answer = await response.text();
        if (!response.ok) throw new Error("the server refused the connection (" + response.status + "): " + answer);
        await peer.setRemoteDescription({ type: "answer", sdp: answer });
    })().catch((error) => link.end(2, "cannot connect through " + base + "/rtc: " + error));
    return handle;
});
EM_JS(int, js_rtc_state, (int handle), { return globalThis.__retreatRtc.links.get(handle).state; });
EM_JS(int, js_rtc_code, (int handle), { return globalThis.__retreatRtc.links.get(handle).code; });
// Cuts the text at `capacity` bytes, ending zero included.
EM_JS(void, js_rtc_reason, (int handle, char* out, int capacity), { stringToUTF8(globalThis.__retreatRtc.links.get(handle).reason, out, capacity); });
EM_JS(double, js_rtc_silence_ms, (int handle), { return performance.now() - globalThis.__retreatRtc.links.get(handle).heard; });
// The size of the oldest queued message, or -1.
EM_JS(int, js_rtc_next_size, (int handle), {
    const link = globalThis.__retreatRtc.links.get(handle);
    return link.queue.length === 0 ? -1 : link.queue[0][1].length;
});
// Copies the oldest queued message (up to `capacity` bytes) into `out` and returns its channel.
EM_JS(int, js_rtc_take, (int handle, unsigned char* out, int capacity), {
    const link = globalThis.__retreatRtc.links.get(handle);
    const [channel, bytes] = link.queue.shift();
    if (channel === 0) link.unreliable -= 1;
    HEAPU8.set(bytes.subarray(0, capacity), out);
    return channel;
});
EM_JS(int, js_rtc_send, (int handle, int channel, const unsigned char* data, int size), {
    const link = globalThis.__retreatRtc.links.get(handle);
    const target = link.channels[channel];
    if (link.state !== 1 || target.readyState !== "open") return 0;
    // A full send queue throws; an exception must not cross into wasm.
    try { target.send(HEAPU8.slice(data, data + size)); } catch (error) { return 0; }
    link.sent = performance.now();
    return 1;
});
EM_JS(int, js_rtc_buffered, (int handle), {
    const link = globalThis.__retreatRtc.links.get(handle);
    return link.channels.length > 0 ? link.channels[0].bufferedAmount : 0;
});
EM_JS(void, js_rtc_close, (int handle), {
    const link = globalThis.__retreatRtc.links.get(handle);
    clearInterval(link.timer);
    link.stopped = true;
    link.peer?.close();
});
EM_JS(void, js_rtc_destroy, (int handle), { globalThis.__retreatRtc.links.delete(handle); });
// clang-format on

namespace retreat::engine_net {

namespace {

std::int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

class WebClient final : public ClientTransport {
public:
    explicit WebClient(const WebRtcClientConfig& config)
        : handle_(js_rtc_open(config.signaling_url.c_str(), channel_label(Channel::Unreliable),
                              channel_label(Channel::Reliable), static_cast<int>(heartbeat_interval_ms),
                              static_cast<int>(config.handshake_timeout_ms))),
          created_ms_(steady_now_ms()),
          handshake_timeout_ms_(config.handshake_timeout_ms),
          liveness_(created_ms_, config.idle_timeout_ms) {}
    WebClient(const WebClient&) = delete;
    WebClient& operator=(const WebClient&) = delete;
    WebClient(WebClient&&) = delete;
    WebClient& operator=(WebClient&&) = delete;
    ~WebClient() override {
        js_rtc_close(handle_);
        js_rtc_destroy(handle_);
    }

    std::vector<ClientEvent> poll() override {
        std::vector<ClientEvent> events;
        if (ended_) {
            return events;
        }
        const std::int64_t now = steady_now_ms();
        const int state = js_rtc_state(handle_);
        if (!connected_ && state == 1) {
            connected_ = true;
            events.emplace_back(ClientConnected{});
        }
        if (connected_) {
            take_messages(events);
            liveness_.heard(now - static_cast<std::int64_t>(js_rtc_silence_ms(handle_)));
        }
        const bool timed_out = liveness_.poll_timed_out(now);
        std::optional<Disconnect> closed;
        if (state == 2) {
            closed = js_disconnect();
        } else if (connected_ && timed_out) {
            closed = Disconnect{.reason = CloseReason::TimedOut, .text = "nothing was heard for the idle timeout"};
        } else if (!connected_ && now - created_ms_ > handshake_timeout_ms_) {
            closed = Disconnect{.reason = CloseReason::Failed, .text = "the channels did not open in time"};
        }
        if (closed) {
            ended_ = true;
            js_rtc_close(handle_);
            events.emplace_back(ClientDisconnected{.why = std::move(*closed)});
        }
        return events;
    }

    SendOutcome send(Channel channel, std::span<const std::uint8_t> bytes) override {
        if (bytes.size() > max_message_bytes(channel)) {
            ++stats_.oversized;
            return SendOutcome::TooLarge;
        }
        if (ended_ ||
            js_rtc_send(handle_, static_cast<int>(channel), bytes.data(), static_cast<int>(bytes.size())) == 0) {
            return SendOutcome::NotConnected;
        }
        stats_.bytes_sent += bytes.size();
        return SendOutcome::Sent;
    }

    [[nodiscard]] bool unreliable_backlogged() const override {
        return js_rtc_buffered(handle_) > 0;
    }

    [[nodiscard]] TransportStats stats() const override {
        return stats_;
    }

    void close() override {
        ended_ = true;
        js_rtc_close(handle_);
    }

private:
    [[nodiscard]] Disconnect js_disconnect() const {
        std::array<char, 1024> text{};
        js_rtc_reason(handle_, text.data(), static_cast<int>(text.size()));
        return {.reason = static_cast<CloseReason>(js_rtc_code(handle_)), .text = text.data()};
    }

    void take_messages(std::vector<ClientEvent>& events) {
        for (int size = js_rtc_next_size(handle_); size >= 0; size = js_rtc_next_size(handle_)) {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
            const Channel channel =
                js_rtc_take(handle_, bytes.data(), size) == 0 ? Channel::Unreliable : Channel::Reliable;
            if (bytes.size() > max_message_bytes(channel)) {
                ++stats_.oversized;
                continue;
            }
            stats_.bytes_received += bytes.size();
            if (channel == Channel::Unreliable && is_heartbeat(bytes)) {
                continue;
            }
            events.emplace_back(ClientPacket{.channel = channel, .bytes = std::move(bytes)});
        }
    }

    int handle_;
    std::int64_t created_ms_;
    std::int64_t handshake_timeout_ms_;
    LivenessTracker liveness_;
    bool connected_ = false;
    bool ended_ = false;
    TransportStats stats_;
};

}  // namespace

std::unique_ptr<ClientTransport> connect_webrtc(const WebRtcClientConfig& config) {
    return std::make_unique<WebClient>(config);
}

}  // namespace retreat::engine_net
