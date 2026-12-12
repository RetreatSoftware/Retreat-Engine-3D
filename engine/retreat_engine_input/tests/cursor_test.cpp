// The cursor rule (ports the tests of crates/retreat_engine/src/analog_input.rs).
#include <gtest/gtest.h>

#include "retreat_engine_input/input.hpp"

namespace retreat::engine_input {
namespace {

using engine_api::CursorCapture;

CursorCapture state(bool wanted, bool captured) {
    return CursorCapture{.wanted = wanted, .captured = captured};
}

TEST(Cursor, without_a_window_capture_follows_the_wish) {
    const CursorStep step = next_cursor_state(state(true, false), false, std::nullopt, false, false);
    EXPECT_EQ(step.state, state(true, true));
}

TEST(Cursor, a_browser_lock_is_asked_for_again_on_a_click_until_granted) {
    const CursorStep waiting = next_cursor_state(state(true, false), true, false, false, false);
    EXPECT_EQ(waiting.state, state(true, false));
    EXPECT_FALSE(waiting.ask_again);
    const CursorStep click = next_cursor_state(waiting.state, true, false, false, true);
    EXPECT_TRUE(click.ask_again);
    const CursorStep granted = next_cursor_state(click.state, true, true, false, false);
    EXPECT_EQ(granted.state, state(true, true));
}

TEST(Cursor, a_lost_lock_or_lost_focus_ends_the_wish) {
    EXPECT_EQ(next_cursor_state(state(true, true), true, false, false, false).state, state(false, false));
    EXPECT_EQ(next_cursor_state(state(true, true), true, std::nullopt, true, false).state, state(false, false));
}

}  // namespace
}  // namespace retreat::engine_input
