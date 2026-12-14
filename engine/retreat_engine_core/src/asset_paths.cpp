#include "retreat_engine_core/asset_paths.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace retreat::engine_core {

namespace {

std::unexpected<AssetError> bad_path(std::string message) {
    return std::unexpected(AssetError{.code = AssetErrorCode::BadPath, .message = std::move(message)});
}

}  // namespace

std::string asset_file_path(std::string_view assets_folder, std::string_view licensed, std::string_view path) {
    const bool is_licensed = path.starts_with(licensed_prefix);
    std::string out(is_licensed ? licensed : assets_folder);
    out += '/';
    out += is_licensed ? path.substr(licensed_prefix.size()) : path;
    return out;
}

std::expected<AssetLocation, AssetError> resolve_asset_location(std::string_view path, std::string_view kind,
                                                                std::span<const std::string_view> extensions,
                                                                bool has_file_system) {
    if (path.starts_with(licensed_prefix)) {
        auto inner = resolve_asset_location(path.substr(licensed_prefix.size()), kind, extensions, false);
        if (inner) {
            inner->path = std::string(licensed_prefix) + inner->path;
        }
        return inner;
    }
    const std::filesystem::path file(path);
    std::string extension = file.extension().string();
    if (!extension.empty()) {
        extension.erase(0, 1);
    }
    std::ranges::transform(extension, extension.begin(),
                           [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (std::ranges::find(extensions, extension) == extensions.end()) {
        std::string message =
            "`" + std::string(path) + "` is not a " + std::string(kind) + "; the file name must end in .";
        for (std::size_t index = 0; index < extensions.size(); ++index) {
            message += index == 0 ? "" : " or .";
            message += extensions[index];
        }
        return bad_path(std::move(message));
    }
    if (file.is_absolute()) {
        if (has_file_system) {
            return AssetLocation{.kind = AssetLocation::Kind::AbsoluteFile, .path = std::string(path)};
        }
        return bad_path("`" + std::string(path) +
                        "` is an absolute path, but the browser has no file system; put the file in the assets "
                        "folder and use a relative path");
    }
    if (std::ranges::any_of(file, [](const std::filesystem::path& part) { return part == ".."; })) {
        return bad_path("`" + std::string(path) +
                        "` leaves the assets folder with `..`; use a path inside the assets folder, or an "
                        "absolute path (native only)");
    }
    std::string relative(path);
    std::ranges::replace(relative, '\\', '/');
    return AssetLocation{.kind = AssetLocation::Kind::AssetFolder, .path = std::move(relative)};
}

}  // namespace retreat::engine_core
