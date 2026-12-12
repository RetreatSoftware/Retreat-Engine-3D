// Saves as `<directory>/<key>.json` (native, and any place with a file system). Keys are module ids, so safe file
// names. A write goes to a temporary file first and is then renamed, so a crash never leaves half a document.
#pragma once

#include <filesystem>

#include "retreat_engine_store/save_store.hpp"

namespace retreat::engine_store {

class FileSaveBackend final : public SaveBackend {
public:
    explicit FileSaveBackend(std::filesystem::path directory) : directory_(std::move(directory)) {}

    [[nodiscard]] std::expected<std::optional<std::string>, std::string> read(std::string_view key) const override;
    [[nodiscard]] std::expected<void, std::string> write(std::string_view key, std::string_view text) override;
    [[nodiscard]] std::expected<bool, std::string> remove(std::string_view key) override;
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> keys() const override;

private:
    [[nodiscard]] std::filesystem::path file_for(std::string_view key) const;
    std::filesystem::path directory_;
};

}  // namespace retreat::engine_store
