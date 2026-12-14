#include "retreat_engine_assets/hot_reload.hpp"

#include <system_error>

namespace retreat::engine_assets {

std::filesystem::path asset_file(const AssetFolder& folder, const std::string& asset_path) {
    std::filesystem::path file(std::u8string(asset_path.begin(), asset_path.end()));
    if (file.is_absolute()) {
        return file;
    }
    return std::filesystem::path(std::u8string(folder.path.begin(), folder.path.end())) / file;
}

bool FileStamps::changed(const std::filesystem::path& file) {
    std::error_code error;
    Stamp now;
    now.time = std::filesystem::last_write_time(file, error);
    if (error) {
        return false;
    }
    now.size = std::filesystem::file_size(file, error);
    if (error || now.size == 0) {
        return false;
    }
    const auto [found, first] = files_.try_emplace(file, Seen{.loaded = now, .last = now});
    if (first) {
        return false;
    }
    Seen& seen = found->second;
    const bool stable = now == seen.last;
    seen.last = now;
    if (!stable || now == seen.loaded) {
        return false;
    }
    seen.loaded = now;
    return true;
}

}  // namespace retreat::engine_assets
