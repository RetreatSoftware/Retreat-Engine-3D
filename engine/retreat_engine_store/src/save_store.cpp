#include "retreat_engine_store/save_store.hpp"

#include <utility>

namespace retreat::engine_store {

namespace {

SaveError backend_error(std::string_view module, std::string_view message) {
    return SaveError{.code = SaveErrorCode::Backend,
                     .message = "saving for module `" + std::string(module) +
                                "` failed in the storage backend: " + std::string(message)};
}

SaveError corrupt_error(std::string_view module, std::string_view reason) {
    return SaveError{.code = SaveErrorCode::Corrupt,
                     .message = "the save of module `" + std::string(module) + "` is damaged (" + std::string(reason) +
                                "); delete it with `save.delete " + std::string(module) + "` or fix the stored text"};
}

std::expected<void, SaveError> check_module_id(std::string_view module) {
    if (is_valid_module_id(module)) {
        return {};
    }
    return std::unexpected(
        SaveError{.code = SaveErrorCode::InvalidModuleId,
                  .message = "`" + std::string(module) +
                             "` is not a valid module id for saving; use letters, digits, `_` and `-` only"});
}

// serde's `Value::as_u64` then `u32::try_from`: a whole non-negative number that fits, never a float.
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
        if (value > UINT32_MAX) {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(value);
    }
    const auto value = found->get<std::int64_t>();
    if (value < 0 || std::cmp_greater(value, UINT32_MAX)) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(value);
}

}  // namespace

std::expected<std::optional<std::string>, std::string> MemorySaveBackend::read(std::string_view key) const {
    const auto found = documents_.find(key);
    if (found == documents_.end()) {
        return std::optional<std::string>{};
    }
    return std::optional<std::string>{found->second};
}

std::expected<void, std::string> MemorySaveBackend::write(std::string_view key, std::string_view text) {
    documents_[std::string(key)] = std::string(text);
    return {};
}

std::expected<bool, std::string> MemorySaveBackend::remove(std::string_view key) {
    const auto found = documents_.find(key);
    if (found == documents_.end()) {
        return false;
    }
    documents_.erase(found);
    return true;
}

std::expected<std::vector<std::string>, std::string> MemorySaveBackend::keys() const {
    std::vector<std::string> keys;
    keys.reserve(documents_.size());
    for (const auto& entry : documents_) {
        keys.push_back(entry.first);
    }
    return keys;
}

std::expected<void, SaveError> SavedData::check_not_newer_than(std::string_view module, std::uint32_t current) const {
    if (version > current) {
        return std::unexpected(SaveError{.code = SaveErrorCode::VersionTooNew,
                                         .message = "the data of module `" + std::string(module) + "` is version " +
                                                    std::to_string(version) + ", but this module reads up to " +
                                                    std::to_string(current) + "; update the module"});
    }
    return {};
}

bool is_valid_module_id(std::string_view id) {
    if (id.empty()) {
        return false;
    }
    for (const char character : id) {
        const bool allowed = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                             (character >= '0' && character <= '9') || character == '_' || character == '-';
        if (!allowed) {
            return false;
        }
    }
    return true;
}

std::string encode_save(std::string_view module, std::uint32_t version, const Json& data) {
    Json document = Json::object();
    document["format"] = save_format_version;
    document["module"] = std::string(module);
    document["version"] = version;
    document["data"] = data;
    return write_json_text(document);
}

std::expected<SavedData, SaveError> decode_save(std::string_view module, std::string_view text) {
    const auto parsed = parse_json_text(text);
    if (!parsed) {
        const std::string reason = "not valid JSON: " + parsed.error().message;
        return std::unexpected(corrupt_error(module, reason));
    }
    const Json& document = *parsed;
    const auto format = field_u32(document, "format");
    if (!format) {
        return std::unexpected(corrupt_error(module, "`format` is missing or not a whole number"));
    }
    if (*format > save_format_version) {
        return std::unexpected(SaveError{.code = SaveErrorCode::FormatTooNew,
                                         .message = "the save of module `" + std::string(module) + "` has format " +
                                                    std::to_string(*format) + ", but this engine reads up to " +
                                                    std::to_string(save_format_version) + "; update the engine"});
    }
    const auto stored_module = document.find("module");
    if (stored_module == document.end() || !stored_module->is_string()) {
        return std::unexpected(corrupt_error(module, "`module` is missing or not text"));
    }
    if (stored_module->get_ref<const std::string&>() != module) {
        return std::unexpected(corrupt_error(module, "it belongs to module `" +
                                                         stored_module->get_ref<const std::string&>() + "`, not `" +
                                                         std::string(module) + "`"));
    }
    const auto version = field_u32(document, "version");
    if (!version) {
        return std::unexpected(corrupt_error(module, "`version` is missing or not a whole number"));
    }
    const auto data = document.find("data");
    if (data == document.end()) {
        return std::unexpected(corrupt_error(module, "`data` is missing"));
    }
    return SavedData{.version = *version, .data = *data};
}

SaveStore SaveStore::in_memory() {
    return SaveStore(std::make_unique<MemorySaveBackend>());
}

std::expected<void, SaveError> SaveStore::save(std::string_view module, std::uint32_t version, const Json& data) {
    if (const auto valid = check_module_id(module); !valid) {
        return std::unexpected(valid.error());
    }
    if (const auto written = backend_->write(module, encode_save(module, version, data)); !written) {
        return std::unexpected(backend_error(module, written.error()));
    }
    return {};
}

std::expected<std::optional<SavedData>, SaveError> SaveStore::load(std::string_view module) const {
    if (const auto valid = check_module_id(module); !valid) {
        return std::unexpected(valid.error());
    }
    const auto text = backend_->read(module);
    if (!text) {
        return std::unexpected(backend_error(module, text.error()));
    }
    if (!text->has_value()) {
        return std::optional<SavedData>{};
    }
    auto decoded = decode_save(module, **text);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    return std::optional<SavedData>{std::move(*decoded)};
}

std::expected<bool, SaveError> SaveStore::remove(std::string_view module) {
    if (const auto valid = check_module_id(module); !valid) {
        return std::unexpected(valid.error());
    }
    const auto removed = backend_->remove(module);
    if (!removed) {
        return std::unexpected(backend_error(module, removed.error()));
    }
    return *removed;
}

std::expected<std::vector<std::string>, SaveError> SaveStore::modules() const {
    auto keys = backend_->keys();
    if (!keys) {
        return std::unexpected(backend_error("(all)", keys.error()));
    }
    return *std::move(keys);
}

}  // namespace retreat::engine_store
