// Ports of the pending_command_work.rs tests.
#include "retreat_engine_core/pending_work.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_core {
namespace {

TEST(PendingWork, busy_until_every_started_piece_finishes) {
    PendingCommandWork work;
    work.start();
    work.start();
    work.finish();
    EXPECT_TRUE(work.is_busy());
    work.finish();
    EXPECT_FALSE(work.is_busy());
}

TEST(PendingWork, a_failure_finishes_the_work_and_is_reported_once) {
    PendingCommandWork work;
    work.start();
    work.fail("disk full");
    EXPECT_FALSE(work.is_busy());
    EXPECT_EQ(work.take_failure(), std::optional<std::string>("disk full"));
    EXPECT_EQ(work.take_failure(), std::nullopt);
}

TEST(PendingWork, finishing_and_noting_progress_both_count_as_progress) {
    PendingCommandWork work;
    const std::uint64_t before = work.progress();
    work.start();
    work.note_progress();
    EXPECT_TRUE(work.is_busy());
    EXPECT_EQ(work.progress(), before + 1);
    work.finish();
    EXPECT_EQ(work.progress(), before + 2);
}

TEST(PendingWork, a_reported_failure_is_not_a_finish_and_failures_come_oldest_first) {
    PendingCommandWork work;
    work.start();
    work.report_failure("first");
    work.report_failure("second");
    EXPECT_TRUE(work.is_busy());
    EXPECT_EQ(work.take_failure(), std::optional<std::string>("first"));
    EXPECT_EQ(work.take_failure(), std::optional<std::string>("second"));
}

TEST(PendingWork, finishing_with_nothing_in_flight_stays_idle) {
    PendingCommandWork work;
    work.finish();
    EXPECT_FALSE(work.is_busy());
}

TEST(PendingCommandWork, abandoning_frees_the_wait_and_changes_the_epoch) {
    PendingCommandWork work;
    work.start();
    work.start();
    const auto before = work.epoch();
    work.abandon();
    EXPECT_FALSE(work.is_busy());
    EXPECT_NE(work.epoch(), before);
}

}  // namespace
}  // namespace retreat::engine_core
