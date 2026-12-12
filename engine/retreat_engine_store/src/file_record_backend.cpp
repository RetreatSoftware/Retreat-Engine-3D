#include "retreat_engine_store/file_record_backend.hpp"

#include <algorithm>
#include <system_error>

#include "retreat_engine_store/file_io.hpp"
#include "retreat_engine_store/record_journal.hpp"

namespace retreat::engine_store {

std::expected<std::unique_ptr<FileRecordBackend>, std::string> FileRecordBackend::open(
    std::filesystem::path directory) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        return std::unexpected("cannot create `" + path_text(directory) + "`: " + error.message());
    }
    auto lock = FolderLock::open(directory / std::string(record_lock_file));
    if (!lock) {
        return std::unexpected(lock.error());
    }
    auto backend = std::make_unique<FileRecordBackend>(Token{}, std::move(directory), *std::move(lock));
    if (const auto guard = backend->locked(); !guard) {
        return std::unexpected(guard.error());
    }
    return backend;
}

std::expected<FolderLock::Guard, std::string> FileRecordBackend::locked() const {
    if (const auto taken = lock_.lock(); !taken) {
        return std::unexpected(taken.error());
    }
    FolderLock::Guard guard(lock_);
    if (const auto finished = finish_interrupted_commit(); !finished) {
        return std::unexpected(finished.error());
    }
    return guard;
}

std::filesystem::path FileRecordBackend::owner_folder(std::string_view owner) const {
    std::filesystem::path folder = directory_;
    std::size_t begin = 0;
    while (true) {
        const std::size_t slash = owner.find('/', begin);
        folder /=
            std::string(owner.substr(begin, slash == std::string_view::npos ? std::string_view::npos : slash - begin));
        if (slash == std::string_view::npos) {
            return folder;
        }
        begin = slash + 1;
    }
}

std::filesystem::path FileRecordBackend::file_for(const RecordKey& key) const {
    return owner_folder(key.owner) / (key.part + ".json");
}

std::filesystem::path FileRecordBackend::journal() const {
    return directory_ / std::string(record_journal_file);
}

std::expected<void, std::string> FileRecordBackend::finish_interrupted_commit() const {
    const auto text = read_text_file(journal());
    if (!text) {
        return std::unexpected(text.error());
    }
    if (!text->has_value()) {
        return {};
    }
    const auto changes = decode_journal(**text);
    if (!changes) {
        return std::unexpected("the unfinished commit in `" + path_text(journal()) + "` is damaged (" +
                               changes.error() + "); look at it, then delete it to drop that commit");
    }
    if (const auto applied = apply(*changes); !applied) {
        return std::unexpected(applied.error());
    }
    return remove_text_file(journal()).transform([](bool) {});
}

std::expected<void, std::string> FileRecordBackend::apply(std::span<const RecordChange> changes) const {
    for (const RecordChange& change : changes) {
        if (change.kind == RecordChange::Kind::Put) {
            if (const auto written = write_text_file_whole(file_for(change.key), change.text); !written) {
                return std::unexpected(written.error());
            }
        } else if (const auto removed = remove_text_file(file_for(change.key)); !removed) {
            return std::unexpected(removed.error());
        }
    }
    return {};
}

std::expected<std::optional<std::string>, std::string> FileRecordBackend::read(const RecordKey& key) const {
    const auto guard = locked();
    if (!guard) {
        return std::unexpected(guard.error());
    }
    return read_text_file(file_for(key));
}

std::expected<std::vector<std::string>, std::string> FileRecordBackend::parts(std::string_view owner) const {
    const auto guard = locked();
    if (!guard) {
        return std::unexpected(guard.error());
    }
    const std::filesystem::path folder = owner_folder(owner);
    std::error_code error;
    if (!std::filesystem::exists(folder, error)) {
        return std::vector<std::string>{};
    }
    const std::filesystem::directory_iterator entries(folder, error);
    if (error) {
        return std::unexpected("cannot list `" + path_text(folder) + "`: " + error.message());
    }
    std::vector<std::string> parts;
    constexpr std::string_view suffix = ".json";
    std::filesystem::directory_iterator entry = entries;
    const std::filesystem::directory_iterator end;
    while (entry != end) {
        std::error_code entry_error;
        const std::string name = path_text(entry->path().filename());
        // Like Rust's `file_type().is_file()`: a symbolic link is not a record.
        if (entry->symlink_status(entry_error).type() == std::filesystem::file_type::regular &&
            name.ends_with(suffix)) {
            parts.push_back(name.substr(0, name.size() - suffix.size()));
        }
        std::error_code step_error;
        entry.increment(step_error);
        if (step_error) {
            return std::unexpected("cannot list `" + path_text(folder) + "`: " + step_error.message());
        }
    }
    std::ranges::sort(parts);
    return parts;
}

std::expected<void, RecordCommitError> FileRecordBackend::commit(std::span<const RecordExpectation> expected,
                                                                 std::span<const RecordChange> changes) {
    const auto backend_failure = [](const std::string& message) {
        return std::unexpected(
            RecordCommitError{.kind = RecordCommitError::Kind::Backend, .key = {}, .message = message});
    };
    const auto guard = locked();
    if (!guard) {
        return backend_failure(guard.error());
    }
    for (const RecordExpectation& expectation : expected) {
        const auto now = read_text_file(file_for(expectation.key));
        if (!now) {
            return backend_failure(now.error());
        }
        const std::optional<std::string_view> view =
            now->has_value() ? std::optional<std::string_view>(**now) : std::nullopt;
        if (!expectation.holds(view)) {
            return std::unexpected(
                RecordCommitError{.kind = RecordCommitError::Kind::Conflict, .key = expectation.key, .message = {}});
        }
    }
    if (const auto journaled = write_text_file_whole(journal(), encode_journal(changes)); !journaled) {
        return backend_failure(journaled.error());
    }
    if (const auto applied = apply(changes); !applied) {
        return backend_failure(applied.error());
    }
    if (const auto removed = remove_text_file(journal()); !removed) {
        return backend_failure(removed.error());
    }
    return {};
}

std::string FileRecordBackend::location() const {
    return "the folder `" + path_text(directory_) + "`";
}

}  // namespace retreat::engine_store
