#include "retreat_engine_store/record_store.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace retreat::engine_store {

namespace {

RecordError corrupt_error(const RecordKey& key, std::string_view reason) {
    return RecordError{.code = RecordErrorCode::Corrupt,
                       .message = "record `" + key.to_text() + "` is damaged (" + std::string(reason) +
                                  "); delete it with `records.delete " + key.owner + " " + key.part +
                                  "` or fix the stored text",
                       .key = key};
}

std::expected<void, RecordError> check_key(const RecordKey& key) {
    if (is_valid_record_owner(key.owner) && is_valid_record_segment(key.part)) {
        return {};
    }
    return std::unexpected(RecordError{
        .code = RecordErrorCode::InvalidKey,
        .message = "record owner `" + key.owner + "` / part `" + key.part + "` is not valid; an owner is 1 to " +
                   std::to_string(max_owner_segments) +
                   " segments joined by `/` and a part is one segment, each of lowercase letters, digits, `_` and "
                   "`-` (at most " +
                   std::to_string(max_record_segment_chars) + ")",
        .key = {}});
}

std::optional<std::uint32_t> field_u32(const Json& document, const char* name) {
    if (!document.is_object()) {
        return std::nullopt;
    }
    const auto found = document.find(name);
    if (found == document.end() || found->is_number_float() || !found->is_number_integer()) {
        return std::nullopt;
    }
    if (found->is_number_unsigned()) {
        const auto value = found->get<std::uint64_t>();
        return value > UINT32_MAX ? std::nullopt : std::optional<std::uint32_t>(static_cast<std::uint32_t>(value));
    }
    const auto value = found->get<std::int64_t>();
    if (value < 0 || std::cmp_greater(value, UINT32_MAX)) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(value);
}

}  // namespace

bool is_valid_record_segment(std::string_view segment) {
    if (segment.empty() || segment.size() > max_record_segment_chars) {
        return false;
    }
    return std::ranges::all_of(segment, [](char character) {
        return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || character == '_' ||
               character == '-';
    });
}

bool is_valid_record_owner(std::string_view owner) {
    std::size_t count = 0;
    std::size_t begin = 0;
    while (true) {
        const std::size_t slash = owner.find('/', begin);
        const std::string_view segment =
            owner.substr(begin, slash == std::string_view::npos ? std::string_view::npos : slash - begin);
        ++count;
        if (count > max_owner_segments || !is_valid_record_segment(segment)) {
            return false;
        }
        if (slash == std::string_view::npos) {
            return true;
        }
        begin = slash + 1;
    }
}

std::expected<void, RecordError> StoredRecord::check_not_newer_than(const RecordKey& key, std::uint32_t current) const {
    if (version > current) {
        return std::unexpected(RecordError{.code = RecordErrorCode::VersionTooNew,
                                           .message = "record `" + key.to_text() + "` holds data version " +
                                                      std::to_string(version) + ", but its module reads up to " +
                                                      std::to_string(current) + "; update the module",
                                           .key = key});
    }
    return {};
}

std::string encode_record(const RecordKey& key, std::uint32_t version, const Json& data) {
    Json document = Json::object();
    document["format"] = record_format_version;
    document["owner"] = key.owner;
    document["part"] = key.part;
    document["version"] = version;
    document["data"] = data;
    return write_json_text(document);
}

std::expected<StoredRecord, RecordError> decode_record(const RecordKey& key, std::string_view text) {
    const auto parsed = parse_json_text(text);
    if (!parsed) {
        return std::unexpected(corrupt_error(key, "not valid JSON: " + parsed.error().message));
    }
    const Json& document = *parsed;
    const auto format = field_u32(document, "format");
    if (!format) {
        return std::unexpected(corrupt_error(key, "`format` is missing or not a whole number"));
    }
    if (*format > record_format_version) {
        return std::unexpected(RecordError{.code = RecordErrorCode::FormatTooNew,
                                           .message = "record `" + key.to_text() + "` has format " +
                                                      std::to_string(*format) + ", but this engine reads up to " +
                                                      std::to_string(record_format_version) + "; update the engine",
                                           .key = key});
    }
    const std::array<std::pair<const char*, const std::string*>, 2> fields{
        std::pair<const char*, const std::string*>{"owner", &key.owner},
        std::pair<const char*, const std::string*>{"part", &key.part}};
    for (const auto& [field, expected] : fields) {
        const auto stored = document.find(field);
        if (stored == document.end() || !stored->is_string()) {
            return std::unexpected(corrupt_error(key, std::string("`") + field + "` is missing or not text"));
        }
        if (stored->get_ref<const std::string&>() != *expected) {
            return std::unexpected(corrupt_error(key, std::string("its `") + field + "` is `" +
                                                          stored->get_ref<const std::string&>() + "`, not `" +
                                                          *expected + "` (copied or moved file?)"));
        }
    }
    const auto version = field_u32(document, "version");
    if (!version) {
        return std::unexpected(corrupt_error(key, "`version` is missing or not a whole number"));
    }
    const auto data = document.find("data");
    if (data == document.end()) {
        return std::unexpected(corrupt_error(key, "`data` is missing"));
    }
    return StoredRecord{.version = *version, .data = *data};
}

bool RecordExpectation::holds(std::optional<std::string_view> stored) const {
    if (!stored && !expected) {
        return true;
    }
    if (stored && expected) {
        const auto now = decode_record(key, *stored);
        return now && *now == *expected;
    }
    return false;
}

// ---- memory backends ----

std::expected<std::optional<std::string>, std::string> MemoryRecordBackend::read(const RecordKey& key) const {
    const auto found = records_.find(key);
    if (found == records_.end()) {
        return std::optional<std::string>{};
    }
    return std::optional<std::string>{found->second};
}

std::expected<std::vector<std::string>, std::string> MemoryRecordBackend::parts(std::string_view owner) const {
    std::vector<std::string> parts;
    for (const auto& entry : records_) {
        if (entry.first.owner == owner) {
            parts.push_back(entry.first.part);
        }
    }
    return parts;
}

std::expected<void, RecordCommitError> MemoryRecordBackend::commit(std::span<const RecordExpectation> expected,
                                                                   std::span<const RecordChange> changes) {
    for (const RecordExpectation& expectation : expected) {
        const auto found = records_.find(expectation.key);
        const std::optional<std::string_view> now =
            found == records_.end() ? std::nullopt : std::optional<std::string_view>(found->second);
        if (!expectation.holds(now)) {
            return std::unexpected(
                RecordCommitError{.kind = RecordCommitError::Kind::Conflict, .key = expectation.key, .message = {}});
        }
    }
    // Nothing can fail half way in memory, so applying in order is all-or-nothing.
    for (const RecordChange& change : changes) {
        if (change.kind == RecordChange::Kind::Put) {
            records_[change.key] = change.text;
        } else {
            records_.erase(change.key);
        }
    }
    return {};
}

std::string MemoryRecordBackend::location() const {
    return "memory";
}

std::unique_ptr<SharedMemoryRecordBackend> SharedMemoryRecordBackend::share() const {
    return std::make_unique<SharedMemoryRecordBackend>(Token{}, shared_);
}

std::expected<std::optional<std::string>, std::string> SharedMemoryRecordBackend::read(const RecordKey& key) const {
    const std::scoped_lock guard(shared_->lock);
    return shared_->records.read(key);
}

std::expected<std::vector<std::string>, std::string> SharedMemoryRecordBackend::parts(std::string_view owner) const {
    const std::scoped_lock guard(shared_->lock);
    return shared_->records.parts(owner);
}

std::expected<void, RecordCommitError> SharedMemoryRecordBackend::commit(std::span<const RecordExpectation> expected,
                                                                         std::span<const RecordChange> changes) {
    const std::scoped_lock guard(shared_->lock);
    return shared_->records.commit(expected, changes);
}

std::string SharedMemoryRecordBackend::location() const {
    return "shared memory";
}

// ---- batch and store ----

RecordBatch& RecordBatch::put(RecordKey key, std::uint32_t version, Json data) {
    steps_.push_back(
        Step{.kind = Step::Kind::Put, .key = std::move(key), .version = version, .data = std::move(data), .owner = {}});
    return *this;
}

RecordBatch& RecordBatch::remove(RecordKey key) {
    steps_.push_back(Step{.kind = Step::Kind::Delete, .key = std::move(key), .version = 0, .data = {}, .owner = {}});
    return *this;
}

RecordBatch& RecordBatch::remove_owner(std::string owner) {
    steps_.push_back(
        Step{.kind = Step::Kind::DeleteOwner, .key = {}, .version = 0, .data = {}, .owner = std::move(owner)});
    return *this;
}

RecordBatch& RecordBatch::expect_unchanged(RecordKey key, std::optional<StoredRecord> expected) {
    expectations_.push_back(RecordExpectation{.key = std::move(key), .expected = std::move(expected)});
    return *this;
}

RecordStore RecordStore::in_memory() {
    return RecordStore(std::make_unique<MemoryRecordBackend>());
}

RecordError RecordStore::backend_error(std::string_view message) const {
    return RecordError{.code = RecordErrorCode::Backend,
                       .message = "the record store in " + backend_->location() + " failed: " + std::string(message),
                       .key = {}};
}

std::expected<std::optional<StoredRecord>, RecordError> RecordStore::read(const RecordKey& key) const {
    if (const auto valid = check_key(key); !valid) {
        return std::unexpected(valid.error());
    }
    const auto text = backend_->read(key);
    if (!text) {
        return std::unexpected(backend_error(text.error()));
    }
    if (!text->has_value()) {
        return std::optional<StoredRecord>{};
    }
    auto decoded = decode_record(key, **text);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    return std::optional<StoredRecord>{std::move(*decoded)};
}

std::expected<std::vector<std::string>, RecordError> RecordStore::parts(std::string_view owner) const {
    if (const auto valid = check_key(RecordKey{.owner = std::string(owner), .part = "parts"}); !valid) {
        return std::unexpected(valid.error());
    }
    auto found = backend_->parts(owner);
    if (!found) {
        return std::unexpected(backend_error(found.error()));
    }
    return *std::move(found);
}

std::expected<void, RecordError> RecordStore::write(const RecordBatch& batch) {
    for (const RecordExpectation& expectation : batch.expectations()) {
        if (const auto valid = check_key(expectation.key); !valid) {
            return std::unexpected(valid.error());
        }
    }
    std::vector<RecordChange> changes;
    for (const RecordBatch::Step& step : batch.steps()) {
        switch (step.kind) {
            case RecordBatch::Step::Kind::Put: {
                if (const auto valid = check_key(step.key); !valid) {
                    return std::unexpected(valid.error());
                }
                changes.push_back(RecordChange{.kind = RecordChange::Kind::Put,
                                               .key = step.key,
                                               .text = encode_record(step.key, step.version, step.data)});
                break;
            }
            case RecordBatch::Step::Kind::Delete: {
                if (const auto valid = check_key(step.key); !valid) {
                    return std::unexpected(valid.error());
                }
                changes.push_back(RecordChange{.kind = RecordChange::Kind::Delete, .key = step.key, .text = {}});
                break;
            }
            case RecordBatch::Step::Kind::DeleteOwner: {
                const auto owned = parts(step.owner);
                if (!owned) {
                    return std::unexpected(owned.error());
                }
                for (const std::string& part : *owned) {
                    changes.push_back(RecordChange{.kind = RecordChange::Kind::Delete,
                                                   .key = RecordKey{.owner = step.owner, .part = part},
                                                   .text = {}});
                }
                break;
            }
        }
    }
    if (changes.empty()) {
        return {};
    }
    const auto committed = backend_->commit(batch.expectations(), changes);
    if (committed) {
        return {};
    }
    if (committed.error().kind == RecordCommitError::Kind::Conflict) {
        const RecordKey& key = committed.error().key;
        return std::unexpected(
            RecordError{.code = RecordErrorCode::Conflict,
                        .message = "record `" + key.to_text() +
                                   "` was changed by another server since it was read, so nothing was written; read it "
                                   "again and decide again",
                        .key = key});
    }
    return std::unexpected(backend_error(committed.error().message));
}

std::expected<void, RecordError> RecordStore::put(RecordKey key, std::uint32_t version, Json data) {
    RecordBatch batch;
    batch.put(std::move(key), version, std::move(data));
    return write(batch);
}

}  // namespace retreat::engine_store
