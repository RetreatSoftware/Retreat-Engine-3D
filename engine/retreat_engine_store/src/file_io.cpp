#include "retreat_engine_store/file_io.hpp"

#include <fstream>
#include <iterator>
#include <system_error>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store {

std::string path_text(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

namespace {

std::string describe(const std::error_code& error) {
    return error.message();
}

}  // namespace

std::expected<std::optional<std::string>, std::string> read_text_file(const std::filesystem::path& file) {
    std::error_code error;
    const bool exists = std::filesystem::exists(file, error);
    if (error) {
        return std::unexpected("cannot read `" + path_text(file) + "`: " + describe(error));
    }
    if (!exists) {
        return std::optional<std::string>{};
    }
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        return std::unexpected("cannot read `" + path_text(file) + "`: the file cannot be opened");
    }
    // One read of the whole file (a byte-by-byte iterator is slow in a debug build).
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    std::string text(size > 0 ? static_cast<std::size_t>(size) : 0, '\0');
    stream.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (stream.bad() || size < 0 || stream.gcount() != static_cast<std::streamsize>(text.size())) {
        return std::unexpected("cannot read `" + path_text(file) + "`: the read failed");
    }
    if (!is_valid_utf8(text)) {
        return std::unexpected("cannot read `" + path_text(file) + "`: stream did not contain valid UTF-8");
    }
    return std::optional<std::string>{std::move(text)};
}

std::expected<void, std::string> write_text_file_whole(const std::filesystem::path& file, std::string_view text) {
    std::error_code error;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), error);
        if (error) {
            return std::unexpected("cannot create `" + path_text(file.parent_path()) + "`: " + describe(error));
        }
    }
    std::filesystem::path temporary = file;
    temporary.replace_extension("json.tmp");
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.close();
        if (!stream) {
            return std::unexpected("cannot write `" + path_text(file) + "`: the temporary file `" +
                                   path_text(temporary) + "` could not be written");
        }
    }
    std::filesystem::rename(temporary, file, error);
    if (error) {
        return std::unexpected("cannot write `" + path_text(file) + "`: " + describe(error));
    }
    return {};
}

std::expected<bool, std::string> remove_text_file(const std::filesystem::path& file) {
    std::error_code error;
    const bool removed = std::filesystem::remove(file, error);
    if (error) {
        return std::unexpected("cannot delete `" + path_text(file) + "`: " + describe(error));
    }
    return removed;
}

}  // namespace retreat::engine_store
