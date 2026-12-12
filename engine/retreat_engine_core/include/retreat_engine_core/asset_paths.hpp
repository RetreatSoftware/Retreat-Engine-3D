// The one rule for file paths that commands load assets from (sounds now; models and textures later): relative paths
// start in the app's `assets` folder, `..` may not leave it, and absolute paths work only where there is a file
// system (native). Rust: asset_paths.rs. Pure.
#pragma once

#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace retreat::engine_core {

enum class AssetErrorCode : std::uint8_t {
    // The path is not allowed: wrong ending, `..`, or absolute without a file system.
    BadPath,
    // The app has no asset source.
    NoSource,
    // The file could not be opened, read or downloaded.
    ReadFailed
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
