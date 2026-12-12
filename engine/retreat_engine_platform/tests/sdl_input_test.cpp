// SDL events to input: the translation on every target, and natively the whole path through SDL's event queue to an
// action's command. SDL_PushEvent puts events where the window system puts them, so no window or focus is needed.
#include "sdl_input.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <variant>
#include <vector>

#include "host.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_platform/platform.hpp"

namespace retreat::engine_platform {
namespace {

using engine_api::InputKey;
using engine_input::InputEvent;
using engine_input::KeyEvent;

// NOLINTBEGIN(cppcoreguidelines-pro-type-union-access): building SDL's C union.
SDL_Event key(SDL_Scancode code, bool down, bool repeat = false) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = code;
    event.key.down = down;
    event.key.repeat = repeat;
    return event;
}

SDL_Event left_button(bool down) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.down = down;
    event.button.x = 10.0F;
    event.button.y = 20.0F;
    return event;
}
// NOLINTEND(cppcoreguidelines-pro-type-union-access)

std::optional<InputKey> translated(SDL_Scancode code) {
    std::vector<InputEvent> out;
    append_input_events(key(code, true), out);
    return out.empty() ? std::nullopt : std::get<KeyEvent>(out.front()).key;
}

TEST(SdlInput, scancodes_become_the_keys_with_the_same_name) {
    EXPECT_EQ(translated(SDL_SCANCODE_A), InputKey::A);
    EXPECT_EQ(translated(SDL_SCANCODE_Z), InputKey::Z);
    EXPECT_EQ(translated(SDL_SCANCODE_0), InputKey::Digit0);
    EXPECT_EQ(translated(SDL_SCANCODE_1), InputKey::Digit1);
    EXPECT_EQ(translated(SDL_SCANCODE_9), InputKey::Digit9);
    EXPECT_EQ(translated(SDL_SCANCODE_SPACE), InputKey::Space);
    EXPECT_EQ(translated(SDL_SCANCODE_RETURN), InputKey::Enter);
    EXPECT_EQ(translated(SDL_SCANCODE_F1), InputKey::F1);
    EXPECT_EQ(translated(SDL_SCANCODE_UP), InputKey::ArrowUp);
    EXPECT_EQ(translated(SDL_SCANCODE_LCTRL), InputKey::ControlLeft);
    EXPECT_EQ(translated(SDL_SCANCODE_F12), std::nullopt);
}

TEST(SdlInput, a_click_carries_its_place_and_text_and_focus_loss_pass_through) {
    std::vector<InputEvent> out;
    append_input_events(left_button(true), out);
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(std::get<engine_input::PointerMoveEvent>(out[0]).y, 20.0F);
    EXPECT_EQ(std::get<KeyEvent>(out[1]).key, InputKey::MouseLeft);
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    append_input_events(lost, out);
    EXPECT_TRUE(std::holds_alternative<engine_input::FocusLostEvent>(out.back()));
}

#if !RETREAT_PLATFORM_IS_WEB
struct Hits {
    int count = 0;
};

engine_api::CommandResult hit_command(engine_api::World& world, const engine_api::CommandArgs& /*args*/) {
    ++world.resource<Hits>().count;
    return engine_api::CommandOutcome::proceed();
}

void add_hit_action(engine_api::App& app) {
    app.insert_resource(Hits{});
    engine_api::register_command(app, "test.hit", "test.hit", &hit_command);
    engine_api::register_action(app, {.id = "hit", .command_line = "test.hit", .default_keys = {InputKey::Space}});
}

TEST(SdlInput, a_key_in_sdls_event_queue_runs_its_action_once) {
    ASSERT_TRUE(SDL_Init(SDL_INIT_EVENTS)) << SDL_GetError();
    {
        engine_core::LaunchOptions options;
        options.headless = true;
        auto host = Host::create(options, std::nullopt, nullptr, false, &add_hit_action);
        ASSERT_TRUE(host.has_value()) << host.error();
        engine_api::World& world = (*host)->world();
        for (SDL_Event event : {key(SDL_SCANCODE_SPACE, true), key(SDL_SCANCODE_SPACE, true, true)}) {
            ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
        }
        EXPECT_FALSE(poll_sdl_input(world));
        (*host)->frame(0);
        (*host)->frame(20'000'000);
        EXPECT_EQ(world.resource<Hits>().count, 1);
        EXPECT_TRUE(world.resource<const engine_api::InputActions>().is_held("hit"));
        SDL_Event release = key(SDL_SCANCODE_SPACE, false);
        ASSERT_TRUE(SDL_PushEvent(&release)) << SDL_GetError();
        EXPECT_FALSE(poll_sdl_input(world));
        (*host)->frame(20'000'000);
        EXPECT_FALSE(world.resource<const engine_api::InputActions>().is_held("hit"));
        EXPECT_EQ(world.resource<Hits>().count, 1);
    }
    SDL_Quit();
}
#endif

}  // namespace
}  // namespace retreat::engine_platform
