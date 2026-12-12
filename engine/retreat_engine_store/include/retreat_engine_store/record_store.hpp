// Server records: the persistent store of an authoritative game server (accounts, characters, chests, balances).
// Port of the Rust `record_store.rs`; the stored text and the folder layout are byte-compatible with it.
//
// Where it exists: only where the game's state is decided (a server, or a game without a network). NEVER on a network
// client: the engine removes the RecordStore resource when it installs a client, so a module that finds none is on a
// client and must not decide anything there.
//
// Keys: a record is one versioned JSON document at a RecordKey: an OWNER (what it is about: `account/alice`,
// `character/alice-1`: 1 to 4 segments joined by `/`) and a PART (the module id that owns the document: one
// segment). A segment is 1 to 64 lowercase letters, digits, `_` and `-`; both become file and folder names.
//
// Atomic writes: `RecordStore::write(RecordBatch)` applies puts and deletes (also "every part of this owner")
// completely or not at all, also across a crash (the file backend journals the batch first). Anything that must change
// two records together is one batch.
//
// Several servers, one store: every world server of a game opens the same records. A backend applies a commit and
// reads only while it holds the store's lock, and a batch may carry EXPECTATIONS (`expect_unchanged`): "this record is
// still exactly what I read (or still absent)". If another server changed it, the whole batch is refused with
// Conflict and nothing is written; read again and decide again.
//
// Stored text: {"data":{},"format":1,"owner":"character/alice-1","part":"player_spawn","version":1}
// `version` is the owning module's data version; it migrates older data itself.
#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store {

inline constexpr std::uint32_t record_format_version = 1;
inline constexpr std::size_t max_owner_segments = 4;
inline constexpr std::size_t max_record_segment_chars = 64;

struct RecordKey {
    std::string owner;
    std::string part;

    [[nodiscard]] bool operator==(const RecordKey&) const = default;
    // Owner first, then part, as the Rust derive.
    [[nodiscard]] auto operator<=>(const RecordKey&) const = default;
    // "<owner> <part>", as the Rust Display.
    [[nodiscard]] std::string to_text() const {
        return owner + " " + part;
    }
};

[[nodiscard]] bool is_valid_record_segment(std::string_view segment);
[[nodiscard]] bool is_valid_record_owner(std::string_view owner);

enum class RecordErrorCode : std::uint8_t {
    InvalidKey,
    Backend,
    Corrupt,
    FormatTooNew,
    VersionTooNew,
    // The batch expected a record unchanged but another server changed it: nothing was written.
    Conflict
};

struct RecordError {
    RecordErrorCode code = RecordErrorCode::Backend;
    // The complete text, as in the Rust build.
    std::string message;
    // The record concerned, for Conflict (and Corrupt, FormatTooNew, VersionTooNew).
    std::optional<RecordKey> key;

    [[nodiscard]] bool operator==(const RecordError&) const = default;
};

// One record as read.
struct StoredRecord {
    std::uint32_t version = 0;
    Json data;

    // Equality as serde's Value (json_equal), not nlohmann's: a record whose data holds `5` is not `5.0`.
    [[nodiscard]] bool operator==(const StoredRecord& other) const {
        return version == other.version && json_equal(data, other.data);
    }
    [[nodiscard]] std::expected<void, RecordError> check_not_newer_than(const RecordKey& key,
                                                                        std::uint32_t current) const;
};

// The text stored for one record.
[[nodiscard]] std::string encode_record(const RecordKey& key, std::uint32_t version, const Json& data);
// Reads stored text back. Pure.
[[nodiscard]] std::expected<StoredRecord, RecordError> decode_record(const RecordKey& key, std::string_view text);

// One change a backend applies, already encoded.
struct RecordChange {
    enum class Kind : std::uint8_t { Put, Delete };
    Kind kind = Kind::Put;
    RecordKey key;
    // The encoded document (Put only).
    std::string text;

    [[nodiscard]] bool operator==(const RecordChange&) const = default;
};

// "The record at `key` is still exactly `expected` (nullopt: still absent)", checked by a backend at the moment of a
// commit.
struct RecordExpectation {
    RecordKey key;
    std::optional<StoredRecord> expected;

    // Whether `stored` (the text at the key now) is what was expected. A damaged record never matches.
    [[nodiscard]] bool holds(std::optional<std::string_view> stored) const;
};

// Why a backend did not commit.
struct RecordCommitError {
    enum class Kind : std::uint8_t { Conflict, Backend };
    Kind kind = Kind::Backend;
    // Conflict: the record whose expectation failed.
    RecordKey key;
    // Backend: how the storage failed.
    std::string message;
};

// Where records physically live. Keys reaching a backend are always valid. A backend several servers share applies
// `commit` and reads under one lock all of them respect.
class RecordBackend {
public:
    RecordBackend() = default;
    RecordBackend(const RecordBackend&) = delete;
    RecordBackend& operator=(const RecordBackend&) = delete;
    RecordBackend(RecordBackend&&) = delete;
    RecordBackend& operator=(RecordBackend&&) = delete;
    virtual ~RecordBackend() = default;

    [[nodiscard]] virtual std::expected<std::optional<std::string>, std::string> read(const RecordKey& key) const = 0;
    // The parts stored for `owner`, sorted by byte.
    [[nodiscard]] virtual std::expected<std::vector<std::string>, std::string> parts(std::string_view owner) const = 0;
    // When every expectation holds, applies every change or none of them, in order (a later change to the same key
    // wins); checking and applying happen under the store's lock.
    [[nodiscard]] virtual std::expected<void, RecordCommitError> commit(std::span<const RecordExpectation> expected,
                                                                        std::span<const RecordChange> changes) = 0;
    // Where the records are, for messages (`the folder `records`` or `memory`).
    [[nodiscard]] virtual std::string location() const = 0;
};

// Records in memory (tests, command scripts, a browser game without a network).
class MemoryRecordBackend final : public RecordBackend {
public:
    [[nodiscard]] std::expected<std::optional<std::string>, std::string> read(const RecordKey& key) const override;
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> parts(std::string_view owner) const override;
    [[nodiscard]] std::expected<void, RecordCommitError> commit(std::span<const RecordExpectation> expected,
                                                                std::span<const RecordChange> changes) override;
    [[nodiscard]] std::string location() const override;

private:
    std::map<RecordKey, std::string> records_;
};

// Records in memory that several stores share (tests of modules whose records more than one server writes). Copies
// share the same records; the mutex is the store's lock.
class SharedMemoryRecordBackend final : public RecordBackend {
    // Only `share` can make a handle from existing records (a public constructor std::make_unique can call).
    struct Token {
        explicit Token() = default;
    };
    struct Shared {
        std::mutex lock;
        MemoryRecordBackend records;
    };

public:
    SharedMemoryRecordBackend() : shared_(std::make_shared<Shared>()) {}
    SharedMemoryRecordBackend(Token, std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}
    // Another handle on the same records.
    [[nodiscard]] std::unique_ptr<SharedMemoryRecordBackend> share() const;

    [[nodiscard]] std::expected<std::optional<std::string>, std::string> read(const RecordKey& key) const override;
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> parts(std::string_view owner) const override;
    [[nodiscard]] std::expected<void, RecordCommitError> commit(std::span<const RecordExpectation> expected,
                                                                std::span<const RecordChange> changes) override;
    [[nodiscard]] std::string location() const override;

private:
    std::shared_ptr<Shared> shared_;
};

// Changes that happen together or not at all. Steps apply in order. Expectations are checked first; one that fails
// refuses the whole batch. Builder methods return the batch itself so calls chain.
class RecordBatch {
public:
    struct Step {
        enum class Kind : std::uint8_t { Put, Delete, DeleteOwner };
        Kind kind = Kind::Put;
        RecordKey key;  // Put, Delete
        std::uint32_t version = 0;
        Json data;          // Put
        std::string owner;  // DeleteOwner
    };

    // Stores `data` (the module's data `version`) at `key`.
    RecordBatch& put(RecordKey key, std::uint32_t version, Json data);
    // Removes the record at `key` (a missing one is fine).
    RecordBatch& remove(RecordKey key);
    // Removes every part of `owner` (a deleted character loses every module's record).
    RecordBatch& remove_owner(std::string owner);
    // Writes the batch only if the record at `key` is still `expected` (what this server read; nullopt: still
    // absent). Use it for every record another server may also change.
    RecordBatch& expect_unchanged(RecordKey key, std::optional<StoredRecord> expected);

    [[nodiscard]] bool is_empty() const {
        return steps_.empty();
    }
    [[nodiscard]] const std::vector<Step>& steps() const {
        return steps_;
    }
    [[nodiscard]] const std::vector<RecordExpectation>& expectations() const {
        return expectations_;
    }

private:
    std::vector<Step> steps_;
    std::vector<RecordExpectation> expectations_;
};

// The server's records (a World resource; see the top of this file for where it exists).
class RecordStore {
public:
    explicit RecordStore(std::unique_ptr<RecordBackend> backend) : backend_(std::move(backend)) {}
    [[nodiscard]] static RecordStore in_memory();

    // Switches to another backend. Records in the old one stay there.
    void replace_backend(std::unique_ptr<RecordBackend> backend) {
        backend_ = std::move(backend);
    }
    [[nodiscard]] std::string location() const {
        return backend_->location();
    }

    [[nodiscard]] std::expected<std::optional<StoredRecord>, RecordError> read(const RecordKey& key) const;
    // The parts stored for `owner`, sorted.
    [[nodiscard]] std::expected<std::vector<std::string>, RecordError> parts(std::string_view owner) const;
    // Applies the whole batch or nothing.
    [[nodiscard]] std::expected<void, RecordError> write(const RecordBatch& batch);
    // Writes one record (a batch of one).
    [[nodiscard]] std::expected<void, RecordError> put(RecordKey key, std::uint32_t version, Json data);

private:
    [[nodiscard]] RecordError backend_error(std::string_view message) const;
    std::unique_ptr<RecordBackend> backend_;
};

}  // namespace retreat::engine_store
