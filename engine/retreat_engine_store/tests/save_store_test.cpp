// Ports of the Rust tests of save_store.rs, plus the reference goldens
// (migration/reference/values/save_documents.json and save_errors.json).
#include "retreat_engine_store/save_store.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "test_support.hpp"

namespace retreat::engine_store {
namespace {

using testing_support::present;
using testing_support::read_golden;

Json parse(const char* text) {
    return *parse_json_text(text);
}

// Rust: a_saved_document_loads_back_with_its_version
TEST(SaveStoreTest, ASavedDocumentLoadsBackWithItsVersion) {
    SaveStore store = SaveStore::in_memory();
    ASSERT_TRUE(store.save("highscore", 3, parse(R"({"best":120})")).has_value());
    const auto loaded = store.load("highscore");
    ASSERT_TRUE(loaded.has_value());
    ASSERT_TRUE(loaded->has_value());
    EXPECT_EQ(present(loaded).version, 3U);
    EXPECT_TRUE(json_equal(present(loaded).data, parse(R"({"best":120})")));
}

// Rust: the_stored_text_has_the_documented_shape
TEST(SaveStoreTest, TheStoredTextHasTheDocumentedShape) {
    EXPECT_EQ(encode_save("highscore", 3, parse(R"({"score":120})")),
              R"({"data":{"score":120},"format":1,"module":"highscore","version":3})");
}

// Rust: nothing_saved_loads_as_none_and_delete_reports_it
TEST(SaveStoreTest, NothingSavedLoadsAsNoneAndDeleteReportsIt) {
    SaveStore store = SaveStore::in_memory();
    const auto loaded = store.load("m");
    ASSERT_TRUE(loaded.has_value());
    EXPECT_FALSE(loaded->has_value());
    EXPECT_EQ(store.remove("m").value_or(true), false);
    ASSERT_TRUE(store.save("m", 1, Json(1)).has_value());
    EXPECT_EQ(store.remove("m").value_or(false), true);
}

// Rust: modules_lists_the_saved_ids_sorted
TEST(SaveStoreTest, ModulesListsTheSavedIdsSorted) {
    SaveStore store = SaveStore::in_memory();
    ASSERT_TRUE(store.save("zeta", 1, Json(1)).has_value());
    ASSERT_TRUE(store.save("alpha", 1, Json(1)).has_value());
    ASSERT_TRUE(store.save("Mid", 1, Json(1)).has_value());
    const auto modules = store.modules();
    ASSERT_TRUE(modules.has_value());
    EXPECT_EQ(*modules, (std::vector<std::string>{"Mid", "alpha", "zeta"}));
}

// Rust: module_ids_must_be_safe_for_file_names
TEST(SaveStoreTest, ModuleIdsMustBeSafeForFileNames) {
    SaveStore store = SaveStore::in_memory();
    for (const char* bad : {"", "a/b", "a b", "..", "a.b", "é"}) {
        const auto saved = store.save(bad, 1, Json(1));
        ASSERT_FALSE(saved.has_value()) << bad;
        EXPECT_EQ(saved.error().code, SaveErrorCode::InvalidModuleId);
    }
    EXPECT_FALSE(store.load("a/b").has_value());
    EXPECT_FALSE(store.remove("a/b").has_value());
}

// Rust: damaged_documents_are_reported_with_the_reason (and every case of save_errors.json)
TEST(SaveStoreTest, DamagedDocumentsAreReportedWithTheReason) {
    const Json golden = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/save_errors.json");
    for (const Json& entry : golden.at("decode")) {
        const auto result = decode_save(entry.at("module").get<std::string>(), entry.at("text").get<std::string>());
        ASSERT_FALSE(result.has_value()) << entry.at("text").get<std::string>();
        EXPECT_EQ(result.error().message, entry.at("result").get<std::string>());
    }
}

TEST(SaveStoreTest, ModuleIdRuleAndMessagesMatchTheReference) {
    const Json golden = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/save_errors.json");
    for (const Json& pair : golden.at("is_valid_module_id")) {
        EXPECT_EQ(is_valid_module_id(pair.at(0).get<std::string>()), pair.at(1).get<bool>())
            << pair.at(0).get<std::string>();
    }
    SaveStore store = SaveStore::in_memory();
    EXPECT_EQ(store.save("bad id", 1, Json(1)).error().message, golden.at("invalid_module_id").get<std::string>());
    const SavedData data{.version = 3, .data = Json(1)};
    EXPECT_EQ(data.check_not_newer_than("m", 2).error().message, golden.at("version_too_new").get<std::string>());
}

// Rust: a_newer_format_is_refused
TEST(SaveStoreTest, ANewerFormatIsRefused) {
    const auto result = decode_save("m", R"({"format":2,"module":"m","version":1,"data":1})");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, SaveErrorCode::FormatTooNew);
}

// Rust: a_module_reading_newer_data_is_refused_but_older_data_is_returned
TEST(SaveStoreTest, ANewerModuleVersionIsRefusedButOlderDataIsReturned) {
    const SavedData data{.version = 3, .data = Json(1)};
    const auto refused = data.check_not_newer_than("m", 2);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code, SaveErrorCode::VersionTooNew);
    EXPECT_TRUE(data.check_not_newer_than("m", 3).has_value());
    EXPECT_TRUE(data.check_not_newer_than("m", 4).has_value());
}

class FailingSaveBackend final : public SaveBackend {
public:
    [[nodiscard]] std::expected<std::optional<std::string>, std::string> read(std::string_view) const override {
        return std::unexpected("disk on fire");
    }
    [[nodiscard]] std::expected<void, std::string> write(std::string_view, std::string_view) override {
        return std::unexpected("disk on fire");
    }
    [[nodiscard]] std::expected<bool, std::string> remove(std::string_view) override {
        return std::unexpected("disk on fire");
    }
    [[nodiscard]] std::expected<std::vector<std::string>, std::string> keys() const override {
        return std::unexpected("disk on fire");
    }
};

// Rust: a_failing_backend_names_the_module
TEST(SaveStoreTest, AFailingBackendNamesTheModule) {
    SaveStore store(std::make_unique<FailingSaveBackend>());
    const auto saved = store.save("m", 1, Json(1));
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(saved.error().code, SaveErrorCode::Backend);
    EXPECT_NE(saved.error().message.find("`m`"), std::string::npos) << saved.error().message;
    EXPECT_NE(saved.error().message.find("disk on fire"), std::string::npos);
}

// migration/reference/values/save_documents.json: encode_save gives the recorded text, decode gives the version and
// data back.
TEST(SaveStoreTest, EncodingEveryReferenceDocumentGivesTheRecordedBytes) {
    const Json documents = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/save_documents.json");
    ASSERT_GE(documents.size(), 20U);
    for (const Json& entry : documents) {
        const std::string module = entry.at("module").get<std::string>();
        const auto& text = entry.at("written_text").get_ref<const std::string&>();
        const auto decoded = decode_save(module, text);
        ASSERT_TRUE(decoded.has_value()) << text;
        EXPECT_EQ(decoded->version, entry.at("version").get<std::uint32_t>());
        EXPECT_EQ(encode_save(module, decoded->version, decoded->data), text);
    }
}

}  // namespace
}  // namespace retreat::engine_store
