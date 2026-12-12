// Ports of the Rust tests of record_store.rs, plus the reference goldens (record_documents.json, record_errors.json,
// record_journal.json).
#include "retreat_engine_store/record_store.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "retreat_engine_store/record_journal.hpp"
#include "test_support.hpp"

namespace retreat::engine_store {
namespace {

using testing_support::present;
using testing_support::read_golden;

Json parse(const char* text) {
    return *parse_json_text(text);
}

RecordKey key(const char* owner, const char* part) {
    return RecordKey{.owner = owner, .part = part};
}

// Rust: owners_and_parts_are_lowercase_segments (and record_errors.json segments / owner_depth)
TEST(RecordStoreTest, OwnersAndPartsAreLowercaseSegments) {
    const Json golden = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/record_errors.json");
    for (const Json& entry : golden.at("segments")) {
        const std::string text = entry.at("text").get<std::string>();
        EXPECT_EQ(is_valid_record_segment(text), entry.at("segment").get<bool>()) << text;
        EXPECT_EQ(is_valid_record_owner(text), entry.at("owner").get<bool>()) << text;
    }
    for (const Json& entry : golden.at("owner_depth")) {
        EXPECT_EQ(is_valid_record_owner(entry.at("text").get<std::string>()), entry.at("owner").get<bool>());
    }
    EXPECT_TRUE(is_valid_record_segment(std::string(64, 'a')));
    EXPECT_FALSE(is_valid_record_segment(std::string(65, 'a')));
}

// Rust: a_record_round_trips_and_its_envelope_is_checked
TEST(RecordStoreTest, ARecordRoundTripsAndItsEnvelopeIsChecked) {
    RecordStore store = RecordStore::in_memory();
    ASSERT_TRUE(store.put(key("account/ada", "profile"), 2, parse(R"({"name":"Ada"})")).has_value());
    const auto read = store.read(key("account/ada", "profile"));
    ASSERT_TRUE(read.has_value());
    ASSERT_TRUE(read->has_value());
    EXPECT_EQ(present(read).version, 2U);
    EXPECT_TRUE(json_equal(present(read).data, parse(R"({"name":"Ada"})")));
    EXPECT_EQ(encode_record(key("account/ada", "profile"), 2, parse(R"({"name":"Ada"})")),
              R"({"data":{"name":"Ada"},"format":1,"owner":"account/ada","part":"profile","version":2})");

    const Json golden = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/record_errors.json");
    for (const Json& entry : golden.at("decode")) {
        const auto result = decode_record(key("account/ada", "profile"), entry.at("text").get<std::string>());
        ASSERT_FALSE(result.has_value()) << entry.at("text").get<std::string>();
        EXPECT_EQ(result.error().message, entry.at("result").get<std::string>());
    }
    const StoredRecord record{.version = 5, .data = Json(1)};
    EXPECT_EQ(record.check_not_newer_than(key("account/ada", "profile"), 4).error().message,
              golden.at("version_too_new").get<std::string>());
}

// Rust: a_batch_applies_puts_and_deletes_together
TEST(RecordStoreTest, ABatchAppliesPutsAndDeletesTogether) {
    RecordStore store = RecordStore::in_memory();
    ASSERT_TRUE(store.put(key("character/ada", "bag"), 1, Json(1)).has_value());
    ASSERT_TRUE(store.put(key("character/ada", "stats"), 1, Json(2)).has_value());
    RecordBatch batch;
    batch.put(key("account/ada", "profile"), 1, Json(3)).remove(key("character/ada", "bag"));
    ASSERT_TRUE(store.write(batch).has_value());
    EXPECT_TRUE(store.read(key("account/ada", "profile"))->has_value());
    EXPECT_FALSE(store.read(key("character/ada", "bag"))->has_value());
    EXPECT_EQ(*store.parts("character/ada"), (std::vector<std::string>{"stats"}));

    RecordBatch drop;
    drop.remove_owner("character/ada");
    ASSERT_TRUE(store.write(drop).has_value());
    EXPECT_TRUE(store.parts("character/ada")->empty());
}

// Rust: a_batch_whose_expectation_another_server_broke_writes_nothing
TEST(RecordStoreTest, ABatchWhoseExpectationAnotherServerBrokeWritesNothing) {
    const SharedMemoryRecordBackend shared;
    RecordStore first(shared.share());
    RecordStore second(shared.share());
    ASSERT_TRUE(first.put(key("account/ada", "gold"), 1, Json(10)).has_value());
    const auto seen = *first.read(key("account/ada", "gold"));
    ASSERT_TRUE(second.put(key("account/ada", "gold"), 1, Json(99)).has_value());

    RecordBatch batch;
    batch.put(key("account/ada", "gold"), 1, Json(11)).put(key("account/ada", "other"), 1, Json(1));
    batch.expect_unchanged(key("account/ada", "gold"), seen);
    const auto result = first.write(batch);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, RecordErrorCode::Conflict);
    const Json golden = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/record_errors.json");
    std::string expected_text = golden.at("conflict").get<std::string>();
    expected_text.replace(expected_text.find("profile"), 7, "gold");  // the golden's record is `account/ada profile`
    EXPECT_EQ(result.error().message, expected_text);
    EXPECT_FALSE(first.read(key("account/ada", "other"))->has_value());
    EXPECT_TRUE(json_equal(present(first.read(key("account/ada", "gold"))).data, Json(99)));

    // An expectation that the record is absent holds while it is absent.
    RecordBatch create;
    create.put(key("account/bob", "gold"), 1, Json(1)).expect_unchanged(key("account/bob", "gold"), std::nullopt);
    EXPECT_TRUE(first.write(create).has_value());
    RecordBatch again;
    again.put(key("account/bob", "gold"), 1, Json(2)).expect_unchanged(key("account/bob", "gold"), std::nullopt);
    EXPECT_EQ(first.write(again).error().code, RecordErrorCode::Conflict);
}

// Rust: an_invalid_key_refuses_the_whole_batch
TEST(RecordStoreTest, AnInvalidKeyRefusesTheWholeBatch) {
    RecordStore store = RecordStore::in_memory();
    RecordBatch batch;
    batch.put(key("account/ada", "ok"), 1, Json(1)).put(key("Bad", "p"), 1, Json(1));
    const auto result = store.write(batch);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, RecordErrorCode::InvalidKey);
    const Json golden = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/record_errors.json");
    EXPECT_EQ(result.error().message, golden.at("invalid_key").get<std::string>());
    EXPECT_FALSE(store.read(key("account/ada", "ok"))->has_value());
}

TEST(RecordStoreTest, EveryReferenceDocumentEncodesToTheRecordedBytes) {
    const Json documents = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/record_documents.json");
    ASSERT_GE(documents.size(), 20U);
    for (const Json& entry : documents) {
        const RecordKey record_key{.owner = entry.at("owner").get<std::string>(),
                                   .part = entry.at("part").get<std::string>()};
        const auto& text = entry.at("written_text").get_ref<const std::string&>();
        const auto decoded = decode_record(record_key, text);
        ASSERT_TRUE(decoded.has_value()) << text;
        EXPECT_EQ(decoded->version, entry.at("version").get<std::uint32_t>());
        EXPECT_EQ(encode_record(record_key, decoded->version, decoded->data), text);
    }
}

TEST(RecordStoreTest, TheJournalTextIsTheRecordedText) {
    const Json golden = read_golden(std::string(RETREAT_STORE_VALUES_DIR) + "/record_journal.json");
    const std::string document = encode_record(key("account/ada", "profile"), 1, parse(R"({"n":1})"));
    const std::vector<RecordChange> changes{
        RecordChange{.kind = RecordChange::Kind::Put, .key = key("account/ada", "profile"), .text = document},
        RecordChange{.kind = RecordChange::Kind::Delete, .key = key("account/ada", "old"), .text = ""}};
    const std::string text = encode_journal(changes);
    EXPECT_EQ(text, golden.at("journal_text").get<std::string>());
    const auto back = decode_journal(text);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(*back, changes);
    EXPECT_FALSE(decode_journal("[1]").has_value());
    EXPECT_FALSE(decode_journal("nope").has_value());
}

}  // namespace
}  // namespace retreat::engine_store
