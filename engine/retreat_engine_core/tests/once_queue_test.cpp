// Ports of once_queue.rs: an_id_is_taken_once_until_it_is_forgotten, a_remote_view_request_waits_for_the_view.
#include "retreat_engine_core/once_queue.hpp"

#include <gtest/gtest.h>

namespace retreat::engine_core {
namespace {

using engine_api::effect_memory_ticks;
using engine_api::EffectTime;

TEST(OnceQueue, an_id_is_taken_once_until_it_is_forgotten) {
    OnceQueue<int> queue;
    queue.add("a", EffectTime::Present, 5, 1);
    queue.add("a", EffectTime::Present, 5, 2);
    EXPECT_EQ(queue.take_due(std::nullopt), std::vector<int>{1});
    for (std::uint64_t tick = 0; tick < effect_memory_ticks; ++tick) {
        queue.live_tick();
    }
    queue.add("a", EffectTime::Present, 9, 3);
    EXPECT_TRUE(queue.take_due(std::nullopt).empty()) << "still remembered";
    queue.live_tick();
    queue.add("a", EffectTime::Present, 9, 4);
    EXPECT_EQ(queue.take_due(std::nullopt), std::vector<int>{4});
}

TEST(OnceQueue, a_remote_view_request_waits_for_the_view) {
    OnceQueue<std::string> queue;
    queue.add("late", EffectTime::RemoteView, 20, "late");
    queue.add("now", EffectTime::Present, 20, "now");
    EXPECT_EQ(queue.take_due(10.0), std::vector<std::string>{"now"});
    EXPECT_TRUE(queue.take_due(19.5).empty());
    EXPECT_EQ(queue.take_due(20.0), std::vector<std::string>{"late"});
}

}  // namespace
}  // namespace retreat::engine_core
