// Rust: two_servers_on_one_folder_never_lose_a_change. Native only (the browser build is single-threaded).
#include <gtest/gtest.h>

#include <thread>
#include <vector>

#include "retreat_engine_store/file_record_backend.hpp"
#include "test_support.hpp"

namespace retreat::engine_store {
namespace {

using testing_support::present;

TEST(FileRecordThreadsTest, TwoServersOnOneFolderNeverLoseAChange) {
    const testing_support::TempDirectory directory("threads");
    const RecordKey counter{.owner = "world/counter", .part = "count"};
    constexpr int adds_per_server = 5;  // a commit is a disk write (10 ms)
    const auto run = [&]() {
        auto opened = FileRecordBackend::open(directory.path());
        ASSERT_TRUE(opened.has_value());
        RecordStore store(std::move(*opened));
        int done = 0;
        while (done < adds_per_server) {
            const auto current = store.read(counter);
            ASSERT_TRUE(current.has_value());
            const std::uint64_t value = *current ? (*current)->data.get<std::uint64_t>() : 0;
            RecordBatch batch;
            batch.put(counter, 1, Json(value + 1)).expect_unchanged(counter, *current);
            const auto written = store.write(batch);
            if (written.has_value()) {
                ++done;
            } else {
                ASSERT_EQ(written.error().code, RecordErrorCode::Conflict) << written.error().message;
            }
        }
    };
    std::thread first(run);
    std::thread second(run);
    first.join();
    second.join();
    auto opened = FileRecordBackend::open(directory.path());
    ASSERT_TRUE(opened.has_value());
    const RecordStore store(std::move(*opened));
    EXPECT_EQ(present(store.read(counter)).data.get<std::uint64_t>(), 2U * adds_per_server);
}

}  // namespace
}  // namespace retreat::engine_store
