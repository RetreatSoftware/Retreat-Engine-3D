#include "retreat_engine_net/web_files.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace retreat::engine_net {

namespace {

[[nodiscard]] std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

[[nodiscard]] bool equals_ignoring_case(std::string_view left, std::string_view right) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::ranges::equal(left, right, {}, lower, lower);
}

// The next part of `text` up to `separator`, removed from it.
[[nodiscard]] std::string_view take(std::string_view& text, char separator) {
    const std::size_t end = text.find(separator);
    const std::string_view part = text.substr(0, end);
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    return part;
}

[[nodiscard]] std::optional<std::string> read_file(const std::filesystem::path& file) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
        return std::nullopt;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

bool accepts_encoding(std::string_view accept_encoding, std::string_view coding) {
    // The coding named itself decides; `*` only when it is not named.
    bool any = false;
    while (!accept_encoding.empty()) {
        std::string_view item = take(accept_encoding, ',');
        const std::string_view name = trimmed(take(item, ';'));
        if (!equals_ignoring_case(name, coding) && name != "*") {
            continue;
        }
        bool refused = false;
        while (!item.empty()) {
            const std::string_view parameter = trimmed(take(item, ';'));
            if (!parameter.starts_with("q=")) {
                continue;
            }
            const std::string_view value = trimmed(parameter.substr(2));
            float quality = 1.0F;
            const auto [end, code] = std::from_chars(value.data(), value.data() + value.size(), quality);
            refused = refused || (code == std::errc{} && quality <= 0.0F);
        }
        if (name != "*") {
            return !refused;
        }
        any = any || !refused;
    }
    return any;
}

std::optional<std::string> site_path(std::string_view path) {
    if (!path.starts_with('/')) {
        return std::nullopt;
    }
    path.remove_prefix(1);
    if (path.empty()) {
        return std::string("index.html");
    }
    std::string_view rest = path;
    while (true) {
        const bool last = rest.find('/') == std::string_view::npos;
        const std::string_view part = take(rest, '/');
        // No empty part, `.`, `..`, trailing dot or space (Windows drops them), drive, backslash or control byte.
        const bool unsafe_byte = std::ranges::any_of(part, [](char c) {
            // Built files have ASCII names; other bytes may not convert to a Windows path (which throws).
            return c == '\\' || c == ':' || static_cast<unsigned char>(c) < 0x20 ||
                   static_cast<unsigned char>(c) >= 0x7f;
        });
        if (part.empty() || part.ends_with('.') || part.ends_with(' ') || unsafe_byte) {
            return std::nullopt;
        }
        if (last) {
            return std::string(path);
        }
        if (rest.empty()) {
            return std::nullopt;
        }
    }
}

std::string_view web_content_type(std::string_view path) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 11> types = {{
        {"html", "text/html; charset=utf-8"},
        {"js", "text/javascript; charset=utf-8"},
        {"json", "application/json"},
        {"wasm", "application/wasm"},
        {"png", "image/png"},
        {"glb", "model/gltf-binary"},
        {"gltf", "model/gltf+json"},
        {"wav", "audio/wav"},
        {"ogg", "audio/ogg"},
        {"wgsl", "text/plain; charset=utf-8"},
        {"cmds", "text/plain; charset=utf-8"},
    }};
    const std::size_t dot = path.rfind('.');
    const std::string_view extension = dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1);
    for (const auto& [known, type] : types) {
        if (extension == known) {
            return type;
        }
    }
    return "application/octet-stream";
}

std::optional<WebFile> open_web_file(const std::string& root, std::string_view path, std::string_view accept_encoding) {
    const std::optional<std::string> relative = site_path(path);
    if (!relative) {
        return std::nullopt;
    }
    const auto file_of = [&root](const std::string& name) {
        return std::filesystem::path(root) / std::filesystem::path(std::u8string(name.begin(), name.end()));
    };
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 2> copies = {
        {{"br", ".br"}, {"gzip", ".gz"}}};
    for (const auto& [coding, suffix] : copies) {
        if (!accepts_encoding(accept_encoding, coding)) {
            continue;
        }
        if (auto bytes = read_file(file_of(*relative + std::string(suffix)))) {
            return WebFile{.bytes = std::move(*bytes),
                           .content_type = std::string(web_content_type(*relative)),
                           .encoding = std::string(coding)};
        }
    }
    auto bytes = read_file(file_of(*relative));
    if (!bytes) {
        return std::nullopt;
    }
    return WebFile{
        .bytes = std::move(*bytes), .content_type = std::string(web_content_type(*relative)), .encoding = {}};
}

}  // namespace retreat::engine_net
