#include "retreat_engine_store/record_journal.hpp"

namespace retreat::engine_store {

namespace {

std::expected<std::string, std::string> text_of(const Json& step, const char* field) {
    const auto found = step.find(field);
    if (!step.is_object() || found == step.end() || !found->is_string()) {
        return std::unexpected(std::string("a change has no text `") + field + "`");
    }
    return found->get<std::string>();
}

std::expected<RecordKey, std::string> key_of(const Json& step) {
    auto owner = text_of(step, "owner");
    if (!owner) {
        return std::unexpected(owner.error());
    }
    auto part = text_of(step, "part");
    if (!part) {
        return std::unexpected(part.error());
    }
    return RecordKey{.owner = *std::move(owner), .part = *std::move(part)};
}

}  // namespace

std::string encode_journal(std::span<const RecordChange> changes) {
    Json steps = Json::array();
    for (const RecordChange& change : changes) {
        Json inner = Json::object();
        inner["owner"] = change.key.owner;
        inner["part"] = change.key.part;
        Json step = Json::object();
        if (change.kind == RecordChange::Kind::Put) {
            inner["text"] = change.text;
            step["put"] = std::move(inner);
        } else {
            step["delete"] = std::move(inner);
        }
        steps.push_back(std::move(step));
    }
    return write_json_text(steps);
}

std::expected<std::vector<RecordChange>, std::string> decode_journal(std::string_view text) {
    const auto parsed = parse_json_text(text);
    if (!parsed) {
        return std::unexpected("not valid JSON: " + parsed.error().message);
    }
    if (!parsed->is_array()) {
        return std::unexpected("not a list of changes");
    }
    std::vector<RecordChange> changes;
    for (const Json& step : *parsed) {
        const auto put = step.is_object() ? step.find("put") : step.end();
        const auto remove = step.is_object() ? step.find("delete") : step.end();
        if (step.is_object() && put != step.end()) {
            auto key = key_of(*put);
            if (!key) {
                return std::unexpected(key.error());
            }
            auto change_text = text_of(*put, "text");
            if (!change_text) {
                return std::unexpected(change_text.error());
            }
            changes.push_back(
                RecordChange{.kind = RecordChange::Kind::Put, .key = *std::move(key), .text = *std::move(change_text)});
        } else if (step.is_object() && remove != step.end()) {
            auto key = key_of(*remove);
            if (!key) {
                return std::unexpected(key.error());
            }
            changes.push_back(RecordChange{.kind = RecordChange::Kind::Delete, .key = *std::move(key), .text = {}});
        } else {
            return std::unexpected("a change is neither `put` nor `delete`");
        }
    }
    return changes;
}

}  // namespace retreat::engine_store
