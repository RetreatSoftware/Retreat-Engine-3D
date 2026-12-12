// Whole-file text helpers of the file backends. Binary mode always (no newline translation, no Ctrl-Z end of file on
// Windows): a document is bytes and its error positions count bytes. Failure texts say what failed and where.
#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace retreat::engine_store {

// A path as UTF-8 text for messages and key names (`path::string()` uses the ANSI code page on Windows and throws for
// names it cannot hold; Rust prints lossy UTF-8).
[[nodiscard]] std::string path_text(const std::filesystem::path& path);

// The file's text; nullopt when the file does not exist. A file that is not valid UTF-8 is an error (as Rust's
// `read_to_string`): "cannot read `<file>`: stream did not contain valid UTF-8".
[[nodiscard]] std::expected<std::optional<std::string>, std::string> read_text_file(const std::filesystem::path& file);

// Writes `text` to `file` through `<file>.tmp`... exactly `file.with_extension("json.tmp")` of Rust: the temporary
// name is the file name with its extension replaced by `json.tmp` (`a.json` -> `a.json.tmp`), then renamed over `file`,
// so the file is whole or old. Creates the folder. Like Rust, no fsync.
[[nodiscard]] std::expected<void, std::string> write_text_file_whole(const std::filesystem::path& file,
                                                                     std::string_view text);

// Removes `file`; a missing file is fine. True if it existed.
[[nodiscard]] std::expected<bool, std::string> remove_text_file(const std::filesystem::path& file);

}  // namespace retreat::engine_store
