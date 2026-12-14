// Native hot reload (the Rust build's file watcher): textures and shader material files are read again when they
// change on disk. The browser has no asset folder, so nothing is watched there.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace retreat::engine_assets {

/// A resource the native platform inserts: the folder assets are read from, UTF-8. Without it nothing is watched.
struct AssetFolder {
    std::string path{};
};

/// The file `asset_path` (relative to `folder`, or absolute) names.
[[nodiscard]] std::filesystem::path asset_file(const AssetFolder& folder, const std::string& asset_path);

/// Notices files that changed. A change counts once the file looks the same on two polls in a row, so a file still
/// being written is not read.
class FileStamps {  // NOLINT(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
public:
    /// True once for each change after the first time `file` was seen. A missing file never changes.
    [[nodiscard]] bool changed(const std::filesystem::path& file);

private:
    struct Stamp {
        std::filesystem::file_time_type time{};
        std::uintmax_t size = 0;

        [[nodiscard]] bool operator==(const Stamp&) const = default;
    };
    struct Seen {
        Stamp loaded{};
        Stamp last{};
    };
    std::map<std::filesystem::path, Seen> files_;
};

}  // namespace retreat::engine_assets
