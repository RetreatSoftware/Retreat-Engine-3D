// Byte compatibility with real files of the frozen Rust build: every saved file of the engine's reference
// (migration/reference/saves) and every record and save of Dungeon-Crawler's (copied byte for byte into
// tests/data/dungeon_crawler), read and written again, is the same bytes; and the file layout is the recorded one.
#include <gtest/gtest.h>

#include <filesystem>
#include <set>
#include <utility>
#include <string>
#include <vector>

#include "retreat_engine_store/file_record_backend.hpp"
#include "retreat_engine_store/file_save_backend.hpp"
#include "test_support.hpp"

namespace retreat::engine_store {
namespace {

using testing_support::read_all;
using testing_support::TempDirectory;

std::vector<std::filesystem::path> files_under(const std::filesystem::path& root) {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    return files;
}

TEST(ReferenceFilesTest, EverySaveFileWritesBackToTheSameBytes) {
    std::vector<std::filesystem::path> files = files_under(RETREAT_STORE_ENGINE_SAVES_DIR);
    for (auto& file : files_under(std::filesystem::path(RETREAT_STORE_DC_DIR) / "saves")) {
        files.push_back(std::move(file));
    }
    ASSERT_GE(files.size(), 3U);
    for (const auto& file : files) {
        const std::string module = file.stem().string();
        const std::string text = read_all(file);
        const auto decoded = decode_save(module, text);
        ASSERT_TRUE(decoded.has_value()) << file.string() << ": " << decoded.error().message;
        EXPECT_EQ(encode_save(module, decoded->version, decoded->data), text) << file.string();
    }
}

TEST(ReferenceFilesTest, EveryDungeonCrawlerRecordWritesBackToTheSameBytesThroughTheStore) {
    const std::filesystem::path source = std::filesystem::path(RETREAT_STORE_DC_DIR) / "records";
    const auto files = files_under(source);
    ASSERT_GE(files.size(), 50U);
    const TempDirectory target("dc_copy");
    auto opened = FileRecordBackend::open(target.path());
    ASSERT_TRUE(opened.has_value()) << opened.error();
    RecordStore store(std::move(*opened));
    std::set<std::pair<std::size_t, std::string>> kinds_written;
    for (const auto& file : files) {
        // `<set>/<owner segments>/<part>.json`: the first folder is the scenario's records folder.
        const std::filesystem::path relative = std::filesystem::relative(file, source);
        auto iterator = relative.begin();
        ++iterator;  // scenario folder
        std::vector<std::string> segments;
        for (; iterator != relative.end(); ++iterator) {
            segments.push_back(iterator->string());
        }
        const std::string part = file.stem().string();
        segments.pop_back();
        std::string owner;
        for (const auto& segment : segments) {
            owner += (owner.empty() ? "" : "/") + segment;
        }
        const RecordKey record_key{.owner = owner, .part = part};
        const std::string text = read_all(file);
        const auto decoded = decode_record(record_key, text);
        ASSERT_TRUE(decoded.has_value()) << file.string() << ": " << decoded.error().message;
        ASSERT_EQ(encode_record(record_key, decoded->version, decoded->data), text) << file.string();
        // Through the real store (a disk write each, 10 ms): one file of every kind, that is every part name at every
        // depth of owner. Every file's bytes were checked above; what the store adds is where it puts the file.
        if (!kinds_written.insert({segments.size(), part}).second) {
            continue;
        }
        ASSERT_TRUE(store.put(record_key, decoded->version, decoded->data).has_value());
        std::filesystem::path written = target.path();
        for (const auto& segment : segments) {
            written /= segment;
        }
        written /= part + ".json";
        ASSERT_EQ(read_all(written), text) << file.string();
    }
}

}  // namespace
}  // namespace retreat::engine_store
