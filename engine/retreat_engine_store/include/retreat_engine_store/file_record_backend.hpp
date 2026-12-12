// Server records as files (`<directory>/<owner segments>/<part>.json`, one file per record). Owners and parts are
// checked by RecordStore (lowercase letters, digits, `_`, `-`), so they are safe folder and file names everywhere.
//
// All or nothing, also across a crash: a commit first writes every change to `<directory>/journal.json` (temporary
// file renamed into place, so the journal is whole or absent), then applies the changes one by one (each record also
// through a temporary file and a rename), then removes the journal. Opening the folder finishes a journal a crash left,
// so a batch is fully applied or, if the journal never got written, not at all. Applying a journal twice gives the
// same result, so a crash during recovery is harmless.
//
// Several server processes on one folder: every read, listing and commit holds the folder's exclusive lock
// (`<directory>/.lock`, folder_lock.hpp); a commit checks its expectations and applies its changes without another
// process in between. Whoever locks first finishes a journal a crashed process left.
#pragma once

#include <expected>
#include <filesystem>
#include <memory>

#include "retreat_engine_store/folder_lock.hpp"
#include "retreat_engine_store/record_store.hpp"

namespace retreat::engine_store {

inline constexpr std::string_view record_journal_file = "journal.json";
inline constexpr std::string_view record_lock_file = ".lock";

class FileRecordBackend final : public RecordBackend {
    // Only `open` can make one (a public constructor that std::make_unique can call, but no one else can use).
    struct Token {
        explicit Token() = default;
    };

public:
    // Opens (or starts) the records in `directory` and finishes a commit a crash interrupted. The error says what to
    // do (e.g. a damaged journal: look at it, then delete it).
    [[nodiscard]] static std::expected<std::unique_ptr<FileRecordBackend>, std::string> open(
        std::filesystem::path directory);

    [[nodiscard]] std::expected<std::optional<std::string>, std::string> read(const RecordKey& key) const override;
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> parts(std::string_view owner) const override;
    [[nodiscard]] std::expected<void, RecordCommitError> commit(std::span<const RecordExpectation> expected,
                                                                std::span<const RecordChange> changes) override;
    [[nodiscard]] std::string location() const override;

    FileRecordBackend(Token, std::filesystem::path directory, FolderLock lock)
        : directory_(std::move(directory)), lock_(std::move(lock)) {}

private:
    // Takes the folder lock (waiting for another process), then finishes any commit a crashed process left. The
    // guard releases it.
    [[nodiscard]] std::expected<FolderLock::Guard, std::string> locked() const;
    [[nodiscard]] std::expected<void, std::string> finish_interrupted_commit() const;
    [[nodiscard]] std::expected<void, std::string> apply(std::span<const RecordChange> changes) const;
    [[nodiscard]] std::filesystem::path owner_folder(std::string_view owner) const;
    [[nodiscard]] std::filesystem::path file_for(const RecordKey& key) const;
    [[nodiscard]] std::filesystem::path journal() const;

    std::filesystem::path directory_;
    // Locking changes no record, so reading through a const backend is fine.
    mutable FolderLock lock_;
};

}  // namespace retreat::engine_store
