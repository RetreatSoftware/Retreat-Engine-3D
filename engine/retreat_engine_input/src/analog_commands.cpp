// `input.look|set_axis|clear_axis|capture_cursor|release_cursor` and `assert.input_look|input_axis|cursor_wanted|
// cursor_not_wanted`.
#include <cmath>
#include <optional>
#include <string>

#include "input_systems.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/float_text.hpp"
#include "retreat_engine_input/input.hpp"

namespace retreat::engine_input {

using engine_api::AnalogInput;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::CursorCapture;
using engine_api::float_text;
using engine_api::World;

namespace {

// How close a value must be in the assert commands.
constexpr float assert_tolerance = 1.0e-3F;

std::string pair_text(float x, float y) {
    return "[" + float_text(x) + ", " + float_text(y) + "]";
}

// `<command> <dx> <dy>`.
[[nodiscard]] std::expected<coresdk_math::Vec2, CommandError> two_numbers(const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto x = args.parse<float>(0, "dx");
    if (!x) {
        return std::unexpected(x.error());
    }
    const auto y = args.parse<float>(1, "dy");
    if (!y) {
        return std::unexpected(y.error());
    }
    return coresdk_math::Vec2{*x, *y};
}

CommandResult look_command(World& world, const CommandArgs& args) {
    const auto delta = two_numbers(args);
    if (!delta) {
        return std::unexpected(delta.error());
    }
    if (!std::isfinite(delta->x) || !std::isfinite(delta->y)) {
        return std::unexpected(args.failure("the movement must be finite, got " + pair_text(delta->x, delta->y)));
    }
    world.resource<AnalogInput>().add_look(*delta);
    return CommandOutcome::proceed();
}

CommandResult set_axis_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto id = args.parse<std::string>(0, "axis");
    if (!id) {
        return std::unexpected(id.error());
    }
    const auto value = args.parse<float>(1, "value");
    if (!value) {
        return std::unexpected(value.error());
    }
    if (const auto forced = world.resource<AnalogInput>().force_axis(*id, *value); !forced) {
        return std::unexpected(args.failure(forced.error()));
    }
    return CommandOutcome::proceed();
}

CommandResult clear_axis_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto id = args.parse<std::string>(0, "axis");
    if (!id) {
        return std::unexpected(id.error());
    }
    if (const auto cleared = world.resource<AnalogInput>().force_axis(*id, std::nullopt); !cleared) {
        return std::unexpected(args.failure(cleared.error()));
    }
    return CommandOutcome::proceed();
}

template <bool wanted>
CommandResult set_capture_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    world.resource<CursorCapture>().wanted = wanted;
    return CommandOutcome::proceed();
}

template <bool wanted>
CommandResult assert_capture_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    if (world.resource<const CursorCapture>().wanted == wanted) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure(wanted ? "cursor capture is not wanted" : "cursor capture is wanted"));
}

CommandResult assert_look_command(World& world, const CommandArgs& args) {
    const auto expected = two_numbers(args);
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const coresdk_math::Vec2 actual = world.resource<const AnalogInput>().look();
    const float x = actual.x - expected->x;
    const float y = actual.y - expected->y;
    if (std::sqrt((x * x) + (y * y)) <= assert_tolerance) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("look of the last tick is " + pair_text(actual.x, actual.y) + ", expected " +
                                        pair_text(expected->x, expected->y)));
}

CommandResult assert_axis_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto id = args.parse<std::string>(0, "axis");
    if (!id) {
        return std::unexpected(id.error());
    }
    const auto expected = args.parse<float>(1, "value");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const float actual = world.resource<const AnalogInput>().axis(*id);
    if (std::fabs(actual - *expected) <= assert_tolerance) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(
        args.failure("axis `" + *id + "` is " + float_text(actual) + ", expected " + float_text(*expected)));
}

}  // namespace

void install_analog_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "input.look", "input.look <dx> <dy>", &look_command);
    register_command(app, "input.set_axis", "input.set_axis <axis> <value>", &set_axis_command);
    register_command(app, "input.clear_axis", "input.clear_axis <axis>", &clear_axis_command);
    register_command(app, "input.capture_cursor", "input.capture_cursor", &set_capture_command<true>);
    register_command(app, "input.release_cursor", "input.release_cursor", &set_capture_command<false>);
    register_command(app, "assert.input_look", "assert.input_look <dx> <dy>", &assert_look_command);
    register_command(app, "assert.input_axis", "assert.input_axis <axis> <value>", &assert_axis_command);
    register_command(app, "assert.cursor_wanted", "assert.cursor_wanted", &assert_capture_command<true>);
    register_command(app, "assert.cursor_not_wanted", "assert.cursor_not_wanted", &assert_capture_command<false>);
}

}  // namespace retreat::engine_input
