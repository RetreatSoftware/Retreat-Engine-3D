// Saving: a small key/value store modules use to keep their own data between runs, without knowing where it lives.
// Port of the Rust `save_store.rs`; the stored text is byte-compatible with it (json_text.hpp).
//
// Each module owns ONE JSON document, saved under its module id (letters, digits, `_`, `-`: it is a file name and a
// storage key). The engine decides where it goes (a file natively, `localStorage` in the browser, memory under tests
// and command scripts). What is stored is this text (keys sorted, compact):
//     {"data":{"score":120},"format":1,"module":"highscore","version":3}
// `format` is SAVE_FORMAT_VERSION; a newer one is refused. `module` must equal the id it was saved under. `version`
// is the MODULE's own data version: it migrates older data itself (`SavedData::check_not_newer_than`); the engine
// never reads `data`. Saving is local convenience: nothing in a save is trusted by the platform.
#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store {

inline constexpr std::uint32_t save_format_version = 1;

enum class SaveErrorCode : std::uint8_t {
    // The module id is empty or has characters other than letters, digits, `_` and `-`.
    InvalidModuleId,
    // The backend (file system, browser storage) failed.
    Backend,
    // The stored text is not a valid save document.
    Corrupt,
    // The document was written by a newer engine.
    FormatTooNew,
    // The module's data is newer than the module that tries to read it.
    VersionTooNew
};

struct SaveError {
    SaveErrorCode code = SaveErrorCode::Backend;
    // The complete text, as in the Rust build; says where and what to do.
    std::string message;

    [[nodiscard]] bool operator==(const SaveError&) const = default;
};

// Where documents physically live. Keys are module ids. Failures are plain text (the backend's own words).
class SaveBackend {
public:
    SaveBackend() = default;
    SaveBackend(const SaveBackend&) = delete;
    SaveBackend& operator=(const SaveBackend&) = delete;
    SaveBackend(SaveBackend&&) = delete;
    SaveBackend& operator=(SaveBackend&&) = delete;
    virtual ~SaveBackend() = default;

    // The stored text for `key`, or nullopt if nothing is stored.
    [[nodiscard]] virtual std::expected<std::optional<std::string>, std::string> read(std::string_view key) const = 0;
    // Stores `text` under `key`, replacing what was there.
    [[nodiscard]] virtual std::expected<void, std::string> write(std::string_view key, std::string_view text) = 0;
    // Removes `key`; true if something was stored.
    [[nodiscard]] virtual std::expected<bool, std::string> remove(std::string_view key) = 0;
    // Every stored key, sorted by byte.
    [[nodiscard]] virtual std::expected<std::vector<std::string>, std::string> keys() const = 0;
};

// Everything in memory (tests, command scripts, headless runs).
class MemorySaveBackend final : public SaveBackend {
public:
    [[nodiscard]] std::expected<std::optional<std::string>, std::string> read(std::string_view key) const override;
    [[nodiscard]] std::expected<void, std::string> write(std::string_view key, std::string_view text) override;
    [[nodiscard]] std::expected<bool, std::string> remove(std::string_view key) override;
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> keys() const override;

private:
    std::map<std::string, std::string, std::less<>> documents_;
};

// One loaded document.
struct SavedData {
    // The module's own data version, as saved.
    std::uint32_t version = 0;
    // The module's data; the engine never looks inside.
    Json data;

    // Fails with VersionTooNew when the data is newer than `current`, the newest version the module understands.
    // Older data is fine: the module migrates it.
    [[nodiscard]] std::expected<void, SaveError> check_not_newer_than(std::string_view module,
                                                                      std::uint32_t current) const;
};

// Letters, digits, `_` and `-` only (ASCII), at least one.
[[nodiscard]] bool is_valid_module_id(std::string_view id);

// The text to store for a module's document.
[[nodiscard]] std::string encode_save(std::string_view module, std::uint32_t version, const Json& data);

// Reads stored text back. Pure.
[[nodiscard]] std::expected<SavedData, SaveError> decode_save(std::string_view module, std::string_view text);

// The app's save store (a World resource). The engine creates it; modules call it.
class SaveStore {
public:
    explicit SaveStore(std::unique_ptr<SaveBackend> backend) : backend_(std::move(backend)) {}
    // A store in memory (tests and scripts).
    [[nodiscard]] static SaveStore in_memory();

    // Switches to another backend. Data in the old one stays there.
    void replace_backend(std::unique_ptr<SaveBackend> backend) {
        backend_ = std::move(backend);
    }

    [[nodiscard]] std::expected<void, SaveError> save(std::string_view module, std::uint32_t version, const Json& data);
    // The module's document, or nullopt if it never saved.
    [[nodiscard]] std::expected<std::optional<SavedData>, SaveError> load(std::string_view module) const;
    // Deletes the module's document; true if there was one.
    [[nodiscard]] std::expected<bool, SaveError> remove(std::string_view module);
    // Ids of every module that has a document, sorted.
    [[nodiscard]] std::expected<std::vector<std::string>, SaveError> modules() const;

private:
    std::unique_ptr<SaveBackend> backend_;
};

}  // namespace retreat::engine_store
