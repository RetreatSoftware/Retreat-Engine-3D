#include "retreat_engine_core/launch_options.hpp"

#include <algorithm>
#include <charconv>
#include <limits>

#include "retreat_engine_api/command_parse.hpp"
#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_core {

using engine_api::parse_command_value;

namespace {

// Shown after every URL launch-option error (browser builds).
constexpr std::string_view url_usage =
    "usage: page URL `?commands=<path to .cmds>&seed=<whole "
    "number>&real_time=1&lean_scene=1&sound=1&gpu=<webgpu|webgl2>&modules=<a,b>&"
    "connect=<https://host:port>&cert_hash=<64 hex digits>` (all optional)";

// headless apps that run on real time: twice the 64 Hz tick, so a tick waits at most half a tick for its frame.
constexpr double headless_frames_per_second = 128.0;

LaunchError launch_error(const std::string& message) {
    return LaunchError{.message = message + "; " + std::string(launch_usage)};
}

// The value that must follow `flag`.
class ArgumentReader {
public:
    explicit ArgumentReader(std::span<const std::string> args) : args_(args) {}

    [[nodiscard]] bool done() const {
        return next_ >= args_.size();
    }
    [[nodiscard]] const std::string& take_flag() {
        return args_[next_++];
    }
    [[nodiscard]] std::expected<std::string, LaunchError> take_value(std::string_view flag) {
        if (done()) {
            return std::unexpected(launch_error(std::string(flag) + " needs a value"));
        }
        return args_[next_++];
    }

private:
    std::span<const std::string> args_;
    std::size_t next_ = 0;
};

bool is_one_or_true(const std::string& value) {
    return value == "1" || value == "true";
}

bool is_ipv4(std::string_view text) {
    int parts = 0;
    std::size_t index = 0;
    while (true) {
        const std::size_t start = index;
        while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
            ++index;
        }
        const std::size_t length = index - start;
        if (length == 0 || length > 3 || (length > 1 && text[start] == '0')) {
            return false;
        }
        unsigned value = 0;
        std::from_chars(text.data() + start, text.data() + index, value);
        if (value > 255U) {
            return false;
        }
        ++parts;
        if (index == text.size()) {
            return parts == 4;
        }
        if (text[index] != '.' || parts == 4) {
            return false;
        }
        ++index;
    }
}

bool is_ipv6(std::string_view text) {
    if (text.find(':') == std::string_view::npos) {
        return false;
    }
    int groups = 0;
    bool compressed = false;
    std::size_t index = 0;
    if (text.starts_with("::")) {
        compressed = true;
        index = 2;
        if (index == text.size()) {
            return true;
        }
    } else if (text.front() == ':') {
        return false;
    }
    while (index < text.size()) {
        const std::size_t colon = text.find(':', index);
        const std::string_view group =
            text.substr(index, colon == std::string_view::npos ? std::string_view::npos : colon - index);
        const bool last = colon == std::string_view::npos;
        if (last && group.find('.') != std::string_view::npos) {
            // A trailing dotted IPv4 part stands for two groups.
            if (!is_ipv4(group)) {
                return false;
            }
            groups += 2;
        } else {
            if (group.empty() || group.size() > 4 || !std::ranges::all_of(group, [](char c) {
                    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                })) {
                return false;
            }
            ++groups;
        }
        if (last) {
            break;
        }
        index = colon + 1;
        if (index < text.size() && text[index] == ':') {
            if (compressed) {
                return false;
            }
            compressed = true;
            ++index;
            if (index == text.size()) {
                break;
            }
        } else if (index == text.size()) {
            return false;  // a single trailing colon
        }
    }
    return compressed ? groups < 8 : groups == 8;
}

int hex_digit_value(char character) {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    return -1;
}

// Decodes `%XX` escapes (a play token is URL-safe; this only guards against an encoded copy).
std::string percent_decode(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size()) {
        if (text[index] == '%' && index + 2 < text.size() && hex_digit_value(text[index + 1]) >= 0 &&
            hex_digit_value(text[index + 2]) >= 0) {
            out.push_back(static_cast<char>(hex_digit_value(text[index + 1]) * 16 + hex_digit_value(text[index + 2])));
            index += 3;
        } else {
            out.push_back(text[index]);
            ++index;
        }
    }
    return out;
}

}  // namespace

std::vector<std::string> split_module_list(std::string_view list) {
    std::vector<std::string> names;
    while (!list.empty()) {
        const std::size_t comma = list.find(',');
        std::string_view name = list.substr(0, comma);
        list.remove_prefix(comma == std::string_view::npos ? list.size() : comma + 1);
        while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
            name.remove_prefix(1);
        }
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t' || name.back() == '\r')) {
            name.remove_suffix(1);
        }
        if (!name.empty()) {
            names.emplace_back(name);
        }
    }
    return names;
}

std::vector<std::string> modules_of_script(std::string_view script_text) {
    constexpr std::string_view prefix = "# modules:";
    while (!script_text.empty()) {
        const std::size_t end = script_text.find('\n');
        const std::string_view line = script_text.substr(0, end);
        if (line.starts_with(prefix)) {
            return split_module_list(line.substr(prefix.size()));
        }
        script_text.remove_prefix(end == std::string_view::npos ? script_text.size() : end + 1);
    }
    return {};
}

bool is_ip_address(std::string_view text) {
    return !text.empty() && (is_ipv4(text) || is_ipv6(text));
}

std::optional<std::string> play_token_of_fragment(std::string_view fragment) {
    while (fragment.starts_with('#')) {
        fragment.remove_prefix(1);
    }
    constexpr std::string_view prefix = "play_token=";
    std::size_t start = 0;
    while (start <= fragment.size()) {
        const std::size_t end = fragment.find('&', start);
        const std::string_view part =
            fragment.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part.starts_with(prefix)) {
            std::string token = percent_decode(part.substr(prefix.size()));
            if (token.empty()) {
                return std::nullopt;
            }
            return token;
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return std::nullopt;
}

std::chrono::nanoseconds LaunchOptions::headless_frame_wait(bool has_script, bool real_time) {
    if (has_script && !real_time) {
        return std::chrono::nanoseconds::zero();
    }
    return std::chrono::nanoseconds(static_cast<std::int64_t>(1e9 / headless_frames_per_second));
}

std::expected<LaunchOptions, LaunchError> LaunchOptions::from_main_args(int argc, const char* const* argv) {
    std::vector<std::string> args;
    for (int index = 1; index < argc; ++index) {
        args.emplace_back(argv[index]);
    }
    return parse(args);
}

std::expected<LaunchOptions, LaunchError> LaunchOptions::parse(std::span<const std::string> args) {
    LaunchOptions options;
    std::optional<std::string> cert_hash;
    std::optional<std::string> web_directory;
    std::optional<std::uint16_t> web_port;
    std::optional<std::string> lan_address;
    std::optional<std::uint32_t> bot_count;
    std::optional<std::uint32_t> bot_first;
    ArgumentReader reader(args);
    while (!reader.done()) {
        const std::string flag = reader.take_flag();
        if (flag == "--headless") {
            options.headless = true;
        } else if (flag == "--no-render") {
            options.no_render = true;
        } else if (flag == "--software-renderer") {
            options.software_renderer = true;
        } else if (flag == "--real-time") {
            options.real_time = true;
        } else if (flag == "--lean-scene") {
            options.lean_scene = true;
        } else if (flag == "--sound") {
            options.sound = true;
        } else if (flag == "--commands" || flag == "--records-dir" || flag == "--server-offer-file" ||
                   flag == "--serve-web" || flag == "--connect" || flag == "--cert-hash" ||
                   flag == "--identity-token" || flag == "--assets" || flag == "--modules") {
            auto value = reader.take_value(flag);
            if (!value) {
                return std::unexpected(value.error());
            }
            if (flag == "--commands") {
                options.commands_file = *value;
            } else if (flag == "--records-dir") {
                options.records_dir = *value;
            } else if (flag == "--server-offer-file") {
                options.server_offer_file = *value;
            } else if (flag == "--serve-web") {
                web_directory = *value;
            } else if (flag == "--connect") {
                options.net = NetLaunch{.mode = NetLaunch::Mode::Client, .port = 0, .url = *value, .cert_hash = {}};
            } else if (flag == "--modules") {
                options.modules = split_module_list(*value);
            } else if (flag == "--assets") {
                options.assets_folder = *value;
            } else if (flag == "--cert-hash") {
                cert_hash = *value;
            } else {
                options.identity_token = *value;
            }
        } else if (flag == "--seed") {
            const auto value = reader.take_value(flag);
            if (!value) {
                return std::unexpected(value.error());
            }
            const auto seed = parse_command_value<std::uint64_t>(*value);
            if (!seed) {
                return std::unexpected(launch_error("--seed `" + *value + "` is not a whole number from 0 to " +
                                                    std::to_string(std::numeric_limits<std::uint64_t>::max()) + ": " +
                                                    seed.error()));
            }
            options.seed = *seed;
        } else if (flag == "--server") {
            const auto value = reader.take_value(flag);
            if (!value) {
                return std::unexpected(value.error());
            }
            const auto port = parse_command_value<std::uint16_t>(*value);
            if (!port) {
                return std::unexpected(
                    launch_error("--server `" + *value + "` is not a UDP port from 0 to 65535: " + port.error()));
            }
            options.net = NetLaunch{.mode = NetLaunch::Mode::Server, .port = *port, .url = {}, .cert_hash = {}};
        } else if (flag == "--web-port") {
            const auto value = reader.take_value(flag);
            if (!value) {
                return std::unexpected(value.error());
            }
            const auto port = parse_command_value<std::uint16_t>(*value);
            if (!port) {
                return std::unexpected(
                    launch_error("--web-port `" + *value + "` is not a TCP port from 0 to 65535: " + port.error()));
            }
            web_port = *port;
        } else if (flag == "--lan-address") {
            const auto value = reader.take_value(flag);
            if (!value) {
                return std::unexpected(value.error());
            }
            if (!is_ip_address(*value)) {
                return std::unexpected(
                    launch_error("--lan-address `" + *value + "` is not an IP address: invalid IP address syntax"));
            }
            lan_address = *value;
        } else if (flag == "--bots") {
            const auto value = reader.take_value(flag);
            if (!value) {
                return std::unexpected(value.error());
            }
            const auto count = parse_command_value<std::uint32_t>(*value);
            if (!count || *count < 1 || *count > max_bots_per_process) {
                return std::unexpected(launch_error("--bots `" + *value + "` is not a count from 1 to " +
                                                    std::to_string(max_bots_per_process)));
            }
            bot_count = *count;
        } else if (flag == "--bot-first") {
            const auto value = reader.take_value(flag);
            if (!value) {
                return std::unexpected(value.error());
            }
            const auto first = parse_command_value<std::uint32_t>(*value);
            if (!first || *first < 1) {
                return std::unexpected(launch_error("--bot-first `" + *value + "` is not a bot number of 1 or more"));
            }
            bot_first = *first;
        } else {
            return std::unexpected(launch_error("unknown launch argument `" + flag + "`"));
        }
    }
    if (options.no_render && !options.headless) {
        return std::unexpected(launch_error("--no-render only makes sense with --headless (a window needs the GPU)"));
    }
    if (cert_hash) {
        if (options.net.mode != NetLaunch::Mode::Client) {
            return std::unexpected(launch_error("--cert-hash only makes sense with --connect"));
        }
        options.net.cert_hash = cert_hash;
    }
    if (options.identity_token && options.net.mode != NetLaunch::Mode::Client) {
        return std::unexpected(launch_error("--identity-token only makes sense with --connect"));
    }
    if (options.server_offer_file && options.net.mode != NetLaunch::Mode::Server) {
        return std::unexpected(launch_error("--server-offer-file only makes sense with --server"));
    }
    if (web_directory) {
        if (options.net.mode != NetLaunch::Mode::Server) {
            return std::unexpected(launch_error("--serve-web only makes sense with --server"));
        }
        options.web = WebServeLaunch{
            .directory = *web_directory, .port = web_port.value_or(default_web_port), .lan_address = lan_address};
    } else if (web_port || lan_address) {
        return std::unexpected(launch_error("--web-port and --lan-address only make sense with --serve-web"));
    }
    if (bot_count) {
        if (options.net.mode != NetLaunch::Mode::Client || !options.commands_file) {
            return std::unexpected(launch_error(
                "--bots needs --connect (the server the bots join) and --commands (the script every bot runs, "
                "`{bot}` replaced by its number)"));
        }
        // A bot never draws, and its script keeps pace with the other machines.
        options.headless = true;
        options.no_render = true;
        options.real_time = true;
        options.bots = BotsLaunch{.count = *bot_count, .first = bot_first.value_or(1)};
    } else if (bot_first) {
        return std::unexpected(launch_error("--bot-first only makes sense with --bots"));
    }
    return options;
}

std::expected<LaunchOptions, LaunchError> LaunchOptions::from_url_query_pairs(
    std::span<const std::pair<std::string, std::string>> pairs) {
    const auto url_error = [](const std::string& message) {
        return LaunchError{.message = message + "; " + std::string(url_usage)};
    };
    LaunchOptions options;
    std::optional<std::string> cert_hash;
    for (const auto& [key, value] : pairs) {
        if (key == "commands") {
            options.commands_file = value;
        } else if (key == "real_time") {
            options.real_time = is_one_or_true(value);
        } else if (key == "modules") {
            options.modules = split_module_list(value);
        } else if (key == "lean_scene") {
            options.lean_scene = is_one_or_true(value);
        } else if (key == "sound") {
            options.sound = is_one_or_true(value);
        } else if (key == "gpu") {
            if (value == "webgpu") {
                options.gpu = GpuChoice::WebGpu;
            } else if (value == "webgl2") {
                options.gpu = GpuChoice::WebGl2;
            } else if (value != "auto") {
                return std::unexpected(url_error("gpu `" + value + "` is not `webgpu`, `webgl2` or `auto`"));
            }
        } else if (key == "connect") {
            options.net = NetLaunch{.mode = NetLaunch::Mode::Client, .port = 0, .url = value, .cert_hash = {}};
        } else if (key == "cert_hash") {
            cert_hash = value;
        } else if (key == "seed") {
            const auto seed = parse_command_value<std::uint64_t>(value);
            if (!seed) {
                return std::unexpected(url_error("seed `" + value + "` is not a whole number from 0 to " +
                                                 std::to_string(std::numeric_limits<std::uint64_t>::max()) + ": " +
                                                 seed.error()));
            }
            options.seed = *seed;
        } else {
            return std::unexpected(url_error("unknown URL launch option `" + key + "`"));
        }
    }
    if (cert_hash) {
        if (options.net.mode != NetLaunch::Mode::Client) {
            return std::unexpected(url_error("cert_hash only makes sense with connect"));
        }
        options.net.cert_hash = cert_hash;
    }
    return options;
}

void LaunchOptions::join_offered_server(const ServerOffer& offer) {
    if (net.mode != NetLaunch::Mode::Off) {
        return;
    }
    net = NetLaunch{.mode = NetLaunch::Mode::Client,
                    .port = 0,
                    .url = offer.server_id ? "/api/v1/relay/" + *offer.server_id : std::string(),
                    .cert_hash = std::nullopt};
}

std::expected<std::optional<ServerOffer>, std::string> parse_server_offer(std::string_view text) {
    const auto parsed = engine_store::parse_json_text(text);
    if (parsed && parsed->is_null()) {
        return std::nullopt;
    }
    if (parsed && parsed->is_object() && parsed->contains("server_id")) {
        const engine_store::Json& id = (*parsed)["server_id"];
        if (id.is_null()) {
            return ServerOffer{.server_id = std::nullopt};
        }
        if (id.is_string()) {
            auto value = id.get<std::string>();
            if (value.size() == 32 && value.find_first_not_of("0123456789abcdef") == std::string::npos) {
                return ServerOffer{.server_id = std::move(value)};
            }
        }
    }
    return std::unexpected(R"(retreat-server.json is not `{"server_id": "<32 hex digits>" or null}`: )" +
                           std::string(text.substr(0, 200)));
}

}  // namespace retreat::engine_core
