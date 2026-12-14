// The one rule for file paths that commands load assets from (sounds now; models and textures later): relative paths
// start in the app's `assets` folder, `..` may not leave it, and absolute paths work only where there is a file
// system (native). Rust: asset_paths.rs. Pure.
#pragma once

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace retreat::engine_core {

// Art that is only on some machines (licensed files a game keeps out of git): `licensed://<path>` reads
// `assets_licensed/<path>` beside the `assets` folder natively and over HTTP in the browser. Read only. The prefix
// stays in the location's path; the readers map it (`asset_file_path`).
inline constexpr std::string_view licensed_prefix = "licensed://";
inline constexpr std::string_view licensed_folder = "assets_licensed";
inline constexpr std::string_view assets_folder_name = "assets";

// The file a location's relative path means, as `<folder>/<rest>`: `licensed_folder` for a `licensed://` path,
// `assets_folder` otherwise (an absolute path is returned as it is by the callers).
[[nodiscard]] std::string asset_file_path(std::string_view assets_folder, std::string_view licensed,
                                          std::string_view path);

// The folder `name` beside `folder`, also when `folder` ends in a separator (`--assets sandbox/assets/`).
[[nodiscard]] inline std::filesystem::path folder_beside(const std::filesystem::path& folder, std::string_view name) {
    std::filesystem::path base = folder.lexically_normal();
    if (!base.has_filename()) {
        base = base.parent_path();
    }
    return base.parent_path() / std::filesystem::path(name);
}

enum class AssetErrorCode : std::uint8_t {
    // The path is not allowed: wrong ending, `..`, or absolute without a file system.
    BadPath,
    // The app has no asset source.
    NoSource,
    // The file could not be opened, read or downloaded.
    ReadFailed,
    // The file does not exist (a missing file, or HTTP 404).
    NotFound
};

struct AssetError {
    AssetErrorCode code = AssetErrorCode::BadPath;
    std::string message;
};

struct AssetLocation {
    enum class Kind : std::uint8_t {
        // Inside the assets folder (in the browser: fetched over HTTP).
        AssetFolder,
        // Anywhere on disk. Native only.
        AbsoluteFile
    };
    Kind kind = Kind::AssetFolder;
    // With `/` separators for AssetFolder; as written for AbsoluteFile.
    std::string path;

    [[nodiscard]] bool operator==(const AssetLocation&) const = default;
};

// Where `path` points, or why it is not allowed. `kind` names the expected file in errors ("sound"); `extensions` are
// the accepted endings, lowercase. `has_file_system` is engine_platform's outside tests.
[[nodiscard]] std::expected<AssetLocation, AssetError> resolve_asset_location(
    std::string_view path, std::string_view kind, std::span<const std::string_view> extensions, bool has_file_system);

}  // namespace retreat::engine_core
