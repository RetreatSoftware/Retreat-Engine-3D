// Ports of the Rust tests of native.rs (file saves) and native_records.rs (file records), single process.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "retreat_engine_store/file_record_backend.hpp"
#include "retreat_engine_store/file_save_backend.hpp"
#include "retreat_engine_store/record_journal.hpp"
#include "test_support.hpp"

namespace retreat::engine_store {
namespace {

using testing_support::present;
using testing_support::read_all;
using testing_support::TempDirectory;

RecordKey key(const char* owner, const char* part) {
    return RecordKey{.owner = owner, .part = part};
}

std::unique_ptr<FileRecordBackend> open_records(const std::filesystem::path& directory) {
    auto opened = FileRecordBackend::open(directory);
    EXPECT_TRUE(opened.has_value()) << (opened ? "" : opened.error());
    return opened ? std::move(*opened) : nullptr;
}

// Rust: files_round_trip_list_and_delete
TEST(FileSaveBackendTest, FilesRoundTripListAndDelete) {
    const TempDirectory directory("saves");
    FileSaveBackend backend(directory.path() / "saves");
    EXPECT_FALSE(backend.read("a")->has_value());
    ASSERT_TRUE(backend.write("b", "{}").has_value());
    ASSERT_TRUE(backend.write("a", "[1]").has_value());
    EXPECT_EQ(**backend.read("a"), "[1]");
    EXPECT_EQ(*backend.keys(), (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(*backend.remove("a"), true);
    EXPECT_EQ(*backend.remove("a"), false);
    EXPECT_EQ(*backend.keys(), (std::vector<std::string>{"b"}));
    // No temporary file is left behind.
    for (const auto& entry : std::filesystem::directory_iterator(directory.path() / "saves")) {
        EXPECT_EQ(entry.path().extension(), ".json") << entry.path().string();
    }
}

// Rust: a_save_store_on_files_keeps_its_documents_across_stores
TEST(FileSaveBackendTest, ASaveStoreOnFilesKeepsItsDocumentsAcrossStores) {
    const TempDirectory directory("saves2");
    {
        SaveStore store(std::make_unique<FileSaveBackend>(directory.path()));
        ASSERT_TRUE(store.save("highscore", 2, *parse_json_text(R"({"best":7})")).has_value());
    }
    const SaveStore store(std::make_unique<FileSaveBackend>(directory.path()));
    const auto loaded = store.load("highscore");
    ASSERT_TRUE(loaded.has_value() && loaded->has_value());
    EXPECT_EQ(present(loaded).version, 2U);
    EXPECT_EQ(read_all(directory.path() / "highscore.json"),
              R"({"data":{"best":7},"format":1,"module":"highscore","version":2})");
}

// Rust: records_survive_a_restart_and_a_deleted_owner_loses_every_part
TEST(FileRecordBackendTest, RecordsSurviveARestartAndADeletedOwnerLosesEveryPart) {
    const TempDirectory directory("records");
    {
        RecordStore store(open_records(directory.path()));
        RecordBatch batch;
        batch.put(key("character/ada/c1", "bag"), 1, Json(1)).put(key("character/ada/c1", "stats"), 1, Json(2));
        batch.put(key("account/ada", "profile"), 1, Json(3));
        ASSERT_TRUE(store.write(batch).has_value());
    }
    EXPECT_TRUE(std::filesystem::exists(directory.path() / "character" / "ada" / "c1" / "bag.json"));
    EXPECT_TRUE(std::filesystem::exists(directory.path() / ".lock"));
    EXPECT_FALSE(std::filesystem::exists(directory.path() / "journal.json"));
    RecordStore store(open_records(directory.path()));
    EXPECT_EQ(*store.parts("character/ada/c1"), (std::vector<std::string>{"bag", "stats"}));
    RecordBatch drop;
    drop.remove_owner("character/ada/c1");
    ASSERT_TRUE(store.write(drop).has_value());
    EXPECT_TRUE(store.parts("character/ada/c1")->empty());
    EXPECT_TRUE(store.read(key("account/ada", "profile"))->has_value());
}

// Rust: a_commit_interrupted_by_a_crash_is_finished_on_the_next_start (a journal written by hand, in the text the
// Rust build writes)
TEST(FileRecordBackendTest, ACommitInterruptedByACrashIsFinishedOnTheNextStart) {
    const TempDirectory directory("journal");
    std::filesystem::create_directories(directory.path() / "account" / "ada");
    {
        std::ofstream old(directory.path() / "account" / "ada" / "old.json", std::ios::binary);
        old << "{}";
    }
    const std::string document = encode_record(key("account/ada", "profile"), 1, *parse_json_text(R"({"n":1})"));
    const std::vector<RecordChange> changes{
        RecordChange{.kind = RecordChange::Kind::Put, .key = key("account/ada", "profile"), .text = document},
        RecordChange{.kind = RecordChange::Kind::Delete, .key = key("account/ada", "old"), .text = ""}};
    {
        std::ofstream journal(directory.path() / "journal.json", std::ios::binary);
        journal << encode_journal(changes);
    }
    const RecordStore store(open_records(directory.path()));
    EXPECT_FALSE(std::filesystem::exists(directory.path() / "journal.json"));
    EXPECT_FALSE(std::filesystem::exists(directory.path() / "account" / "ada" / "old.json"));
    EXPECT_EQ(read_all(directory.path() / "account" / "ada" / "profile.json"), document);
}

// Rust: a_stale_write_is_refused_across_two_backends_on_one_folder
TEST(FileRecordBackendTest, AStaleWriteIsRefusedAcrossTwoBackendsOnOneFolder) {
    const TempDirectory directory("two");
    RecordStore first(open_records(directory.path()));
    RecordStore second(open_records(directory.path()));
    ASSERT_TRUE(first.put(key("account/ada", "gold"), 1, Json(10)).has_value());
    const auto seen = *first.read(key("account/ada", "gold"));
    ASSERT_TRUE(second.put(key("account/ada", "gold"), 1, Json(50)).has_value());
    RecordBatch batch;
    batch.put(key("account/ada", "gold"), 1, Json(11)).expect_unchanged(key("account/ada", "gold"), seen);
    const auto result = first.write(batch);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, RecordErrorCode::Conflict);
    EXPECT_TRUE(json_equal(present(second.read(key("account/ada", "gold"))).data, Json(50)));
}

// Rust: a_damaged_journal_stops_the_start_with_a_message_that_says_what_to_do
TEST(FileRecordBackendTest, ADamagedJournalStopsTheStartWithAMessageThatSaysWhatToDo) {
    const TempDirectory directory("damaged");
    std::filesystem::create_directories(directory.path());
    {
        std::ofstream journal(directory.path() / "journal.json", std::ios::binary);
        journal << "not json";
    }
    const auto opened = FileRecordBackend::open(directory.path());
    ASSERT_FALSE(opened.has_value());
    EXPECT_NE(opened.error().find("journal.json"), std::string::npos) << opened.error();
    EXPECT_NE(opened.error().find("damaged"), std::string::npos);
    EXPECT_NE(opened.error().find("delete it"), std::string::npos);
}

TEST(FileRecordBackendTest, ADamagedRecordIsReportedNotHidden) {
    const TempDirectory directory("badrecord");
    const RecordStore store(open_records(directory.path()));
    std::filesystem::create_directories(directory.path() / "account");
    {
        std::ofstream file(directory.path() / "account" / "profile.json", std::ios::binary);
        file << "{";
    }
    const auto result = store.read(key("account", "profile"));
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, RecordErrorCode::Corrupt);
}

}  // namespace
}  // namespace retreat::engine_store
