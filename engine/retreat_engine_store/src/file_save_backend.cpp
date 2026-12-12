#include "retreat_engine_store/file_save_backend.hpp"

#include <algorithm>
#include <system_error>

#include "retreat_engine_store/file_io.hpp"

namespace retreat::engine_store {

std::filesystem::path FileSaveBackend::file_for(std::string_view key) const {
    return directory_ / (std::string(key) + ".json");
}

std::expected<std::optional<std::string>, std::string> FileSaveBackend::read(std::string_view key) const {
    return read_text_file(file_for(key));
}

std::expected<void, std::string> FileSaveBackend::write(std::string_view key, std::string_view text) {
    return write_text_file_whole(file_for(key), text);
}

std::expected<bool, std::string> FileSaveBackend::remove(std::string_view key) {
    return remove_text_file(file_for(key));
}

std::expected<std::vector<std::string>, std::string> FileSaveBackend::keys() const {
    std::error_code error;
    if (!std::filesystem::exists(directory_, error)) {
        return std::vector<std::string>{};
    }
    const std::filesystem::directory_iterator entries(directory_, error);
    if (error) {
        return std::unexpected("cannot list `" + path_text(directory_) + "`: " + error.message());
    }
    std::vector<std::string> keys;
    constexpr std::string_view suffix = ".json";
    std::filesystem::directory_iterator entry = entries;
    const std::filesystem::directory_iterator end;
    while (entry != end) {
        const std::string name = path_text(entry->path().filename());
        if (name.ends_with(suffix)) {
            keys.push_back(name.substr(0, name.size() - suffix.size()));
        }
        std::error_code step_error;
        entry.increment(step_error);
        if (step_error) {
            return std::unexpected("cannot list `" + path_text(directory_) + "`: " + step_error.message());
        }
    }
    std::ranges::sort(keys);
    return keys;
}

}  // namespace retreat::engine_store
