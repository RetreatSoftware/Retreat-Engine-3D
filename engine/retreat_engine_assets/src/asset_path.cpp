#include "retreat_engine_assets/asset_path.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

#include "retreat_engine_core/asset_paths.hpp"

namespace retreat::engine_assets {

namespace {

bool is_absolute(std::string_view path) {
    return path.starts_with('/') || path.starts_with('\\') ||
           (path.size() > 2 && std::isalpha(static_cast<unsigned char>(path[0])) != 0 && path[1] == ':' &&
            (path[2] == '/' || path[2] == '\\'));
}

std::string with_forward_slashes(std::string_view path) {
    std::string out(path);
    std::ranges::replace(out, '\\', '/');
    return out;
}

std::vector<std::string_view> parts_of(std::string_view path) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t end = std::min(path.find('/', start), path.size());
        parts.push_back(path.substr(start, end - start));
        start = end + 1;
    }
    return parts;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    const char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : -1;
}

std::string percent_decoded(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hex_value(text[i + 1]) >= 0 && hex_value(text[i + 2]) >= 0) {
            out += static_cast<char>((hex_value(text[i + 1]) * 16) + hex_value(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

}  // namespace

std::expected<std::string, std::string> resolve_uri(std::string_view file, std::string_view uri) {
    if (file.starts_with(engine_core::licensed_prefix)) {
        auto inner = resolve_uri(file.substr(engine_core::licensed_prefix.size()), uri);
        if (inner) {
            inner->insert(0, engine_core::licensed_prefix);
        }
        return inner;
    }
    const std::string decoded = with_forward_slashes(percent_decoded(uri));
    const auto refuse = [&](std::string_view why) {
        return std::unexpected("`" + std::string(file) + "` refers to `" + std::string(uri) + "`, which " +
                               std::string(why));
    };
    if (decoded.empty() || is_absolute(decoded) || decoded.find(':') != std::string::npos) {
        return refuse("is not a relative file path (only files beside the model can be referenced)");
    }
    const std::string base = with_forward_slashes(file);
    const bool rooted = base.starts_with('/');
    std::vector<std::string_view> out;
    for (const std::string_view part : parts_of(base)) {
        if (!part.empty()) {
            out.push_back(part);
        }
    }
    if (!out.empty()) {
        out.pop_back();  // the file's own name
    }
    for (const std::string_view part : parts_of(decoded)) {
        if (part.empty() || part == ".") {
            continue;
        }
        if (part == "..") {
            if (out.empty()) {
                return refuse("leaves the assets folder");
            }
            out.pop_back();
        } else {
            out.push_back(part);
        }
    }
    std::string result = rooted ? "/" : "";
    for (const std::string_view part : out) {
        if (!result.empty() && !result.ends_with('/')) {
            result += '/';
        }
        result += part;
    }
    return result;
}

}  // namespace retreat::engine_assets
