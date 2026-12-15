// What an app was asked to do at launch: the native command-line arguments and the browser page's URL query. Pure
// parsing (no I/O), so it is tested directly. The server, client, web-serving and bot options are PARSED here
// and used by the network and platform tasks (E3, N*).
//
// Left out on purpose and recorded for the tasks that need them: `ServerOffer::from_json` (needs JSON; E3/E4 with
// the page that reads `retreat-server.json`) and `record_location` (the record store, E4).
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace retreat::engine_core {

// The seed used when `--seed` is not given.
inline constexpr std::uint64_t default_seed = 0;
// Most bot clients one process runs (`--bots`); more bots run in several processes (`--bot-first`). The server's
// default max_connections is 64.
inline constexpr std::uint32_t max_bots_per_process = 64;
// The TCP port of the page served by `--serve-web` unless `--web-port` says otherwise.
inline constexpr std::uint16_t default_web_port = 8443;

// Shown after every launch-argument error.
inline constexpr std::string_view launch_usage =
    "usage: <app> [--commands <script.cmds>] [--seed <whole number>] [--headless [--no-render]] "
    "[--software-renderer] [--real-time] [--lean-scene] [--sound] [--modules <a,b>] [--records-dir <folder>] [--server "
    "<port> "
    "[--server-offer-file <file>] [--serve-web <web build directory> [--web-port <port>] [--lan-address <ip>]] | "
    "--connect <https://host:port> [--cert-hash <64 hex digits>] [--identity-token <token>] [--bots <count> "
    "[--bot-first <number>]]]";

// Whether and how the app takes part in a network game.
struct NetLaunch {
    enum class Mode : std::uint8_t {
        // Single player.
        Off,
        // `--server <port>`: the authoritative server, listening on that UDP port (0 picks a free one).
        Server,
        // `--connect <url>`: a predicting client. `cert_hash` pins a self-signed certificate (as printed by the
        // server); without it the system's certificate authorities are used.
        Client
    };

    Mode mode = Mode::Off;
    std::uint16_t port = 0;
    std::string url;
    std::optional<std::string> cert_hash;

    [[nodiscard]] bool operator==(const NetLaunch&) const = default;
};

// `--bots <count> [--bot-first <number>]` (native only): this process runs `count` bot clients of `--connect`, each a
// real connection running the `--commands` script with `{bot}` replaced by its number (`first`, `first + 1`, ...).
struct BotsLaunch {
    std::uint32_t count = 0;
    std::uint32_t first = 1;

    [[nodiscard]] bool operator==(const BotsLaunch&) const = default;
};

// `--serve-web`: the server also hands the browser build to players on the local network.
struct WebServeLaunch {
    // The web build's output directory (it has `index.html`).
    std::string directory;
    // `--web-port` (0 picks a free one).
    std::uint16_t port = default_web_port;
    // `--lan-address`: this computer's address on the local network, when the detected one is wrong.
    std::optional<std::string> lan_address;

    [[nodiscard]] bool operator==(const WebServeLaunch&) const = default;
};

// What the page's server says about itself (`retreat-server.json`).
struct ServerOffer {
    // The id the website's relay knows the game server by; none when the page's own origin is the game server.
    std::optional<std::string> server_id;

    [[nodiscard]] bool operator==(const ServerOffer&) const = default;
};

// Which graphics API the browser page uses: `?gpu=webgpu|webgl2` (added by task E3 for the browser checks that run
// both). Auto tries WebGPU and falls back to WebGL2. Native always uses WebGPU (Dawn) and ignores this.
enum class GpuChoice : std::uint8_t { Auto, WebGpu, WebGl2 };

struct LaunchError {
    std::string message;

    [[nodiscard]] bool operator==(const LaunchError&) const = default;
};

// The comma-separated names of `--modules`: spaces around a name and empty names are dropped.
[[nodiscard]] std::vector<std::string> split_module_list(std::string_view list);
// The names on a command script's first `# modules: a,b` line; empty without one.
[[nodiscard]] std::vector<std::string> modules_of_script(std::string_view script_text);

struct LaunchOptions {
    // `--commands <file>`: a command script to run, one line per tick.
    std::optional<std::string> commands_file;
    // `--seed <n>`: the seed of the SimulationRng.
    std::uint64_t seed = default_seed;
    // `--headless`: no window; cameras render to an offscreen image (native only).
    bool headless = false;
    // `--no-render` (needs --headless): no GPU at all, nothing is drawn and `snapshot` fails. For processes that
    // only simulate (a server, a network-check client).
    bool no_render = false;
    // `--assets <dir>`: where relative asset paths start (natively; default: what the app passes to `launch`).
    std::optional<std::string> assets_folder;
    // `--software-renderer`: the CPU fallback GPU adapter (WARP on Windows), for machines without a GPU.
    bool software_renderer = false;
    // `--real-time`: a command script runs one line per fixed tick of REAL time instead of as fast as frames come
    // (needed when other machines must keep up, as in network checks).
    bool real_time = false;
    // `--lean-scene` / `?lean_scene=1`: the game may leave out decorative art.
    bool lean_scene = false;
    // `--sound` / `?sound=1`: play real sound even when a script is loaded or `--headless` is set.
    bool sound = false;
    // `?gpu=` (browser only).
    GpuChoice gpu = GpuChoice::Auto;
    // `--server`, `--connect`, `--cert-hash`.
    NetLaunch net;
    // `--serve-web`, `--web-port`, `--lan-address` (a server only).
    std::optional<WebServeLaunch> web;
    // `--modules a,b` / `?modules=a,b`: the optional parts an app that carries several installs, in this order (the
    // module preview app of Retreat-Modules). Without the option, a script's `# modules: a,b` line says it
    // (`modules_of_script`); the engine itself reads neither.
    std::vector<std::string> modules;
    // `--records-dir <folder>`: where a server keeps its records (also under a script).
    std::optional<std::string> records_dir;
    // `--bots`: bot clients instead of one app (implies --headless --no-render --real-time).
    std::optional<BotsLaunch> bots;
    // `--identity-token <token>` (a client), or in the browser the page's `#play_token=<token>` fragment.
    std::optional<std::string> identity_token;
    // `--server-offer-file <file>` (a server): writes `retreat-server.json` there at start.
    std::optional<std::string> server_offer_file;

    [[nodiscard]] bool operator==(const LaunchOptions&) const = default;

    // Parses arguments WITHOUT the program path.
    [[nodiscard]] static std::expected<LaunchOptions, LaunchError> parse(std::span<const std::string> args);
    // Parses `main`'s arguments (skips argv[0], the program's own path).
    [[nodiscard]] static std::expected<LaunchOptions, LaunchError> from_main_args(int argc, const char* const* argv);
    // The browser page's URL query, already split into decoded (key, value) pairs
    // (`?commands=scripts/verify/a.cmds&seed=3`). `--headless` and `--software-renderer` have no browser meaning and
    // are rejected as unknown.
    [[nodiscard]] static std::expected<LaunchOptions, LaunchError> from_url_query_pairs(
        std::span<const std::pair<std::string, std::string>> pairs);

    // How long a headless app waits between frames. Zero for a deterministic script (a command script without
    // --real-time), which runs one tick per frame as fast as the machine can; otherwise time is real (a server, a
    // real-time script) and a frame per tick is enough, so the process does not use a whole core.
    [[nodiscard]] static std::chrono::nanoseconds headless_frame_wait(bool has_script, bool real_time);

    // True when the sound device must stay silent: a command script is loaded or --headless is set (verify runs),
    // unless --sound asks for real playback. Only the output is muted; the logical audio state is unchanged.
    [[nodiscard]] bool sound_muted() const {
        return !sound && (commands_file.has_value() || headless);
    }

    // A page with a server offer joins that server by itself, unless the URL already said `connect`: through the
    // website's relay, or the page's own origin.
    void join_offered_server(const ServerOffer& offer);
};

// Reads `retreat-server.json`: `{"server_id": "<32 hex>" or null}`. A file that says `null` alone (the build's
// placeholder) is no offer. The error says what is wrong.
[[nodiscard]] std::expected<std::optional<ServerOffer>, std::string> parse_server_offer(std::string_view text);

// The play token in a page URL's fragment (`#play_token=<token>`, possibly among other `&` parts), percent-decoded;
// nullopt without one or when it is empty. Pure.
[[nodiscard]] std::optional<std::string> play_token_of_fragment(std::string_view fragment);

// Whether `text` is an IPv4 or IPv6 address (what `--lan-address` takes).
[[nodiscard]] bool is_ip_address(std::string_view text);

}  // namespace retreat::engine_core
