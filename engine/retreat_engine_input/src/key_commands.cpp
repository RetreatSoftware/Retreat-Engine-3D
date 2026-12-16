// `input.key_down|key_up|tap|bind|unbind|list`, `assert.input_held|input_not_held`.
#include <string>

#include "input_systems.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_input/input.hpp"

namespace retreat::engine_input {

using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::InputActions;
using engine_api::InputKey;
using engine_api::World;

namespace {

[[nodiscard]] std::expected<InputKey, CommandError> parse_key(const CommandArgs& args, std::size_t index) {
    const auto name = args.parse<std::string>(index, "key");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto key = engine_api::parse_input_key(*name);
    if (!key) {
        return std::unexpected(args.failure(key.error()));
    }
    return *key;
}

[[nodiscard]] std::expected<std::string, CommandError> parse_action(World& world, const CommandArgs& args) {
    auto id = args.parse<std::string>(0, "action");
    if (!id) {
        return std::unexpected(id.error());
    }
    const auto& actions = world.resource<const InputActions>();
    if (!actions.contains(*id)) {
        std::string ids;
        for (const std::string& known : actions.ids()) {
            ids += (ids.empty() ? "" : ", ") + known;
        }
        return std::unexpected(args.failure("no action `" + *id + "`; actions: " + ids));
    }
    return *id;
}

// `<command> <key>`: the key, after the argument count.
[[nodiscard]] std::expected<InputKey, CommandError> one_key(const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    return parse_key(args, 0);
}

CommandResult key_down_command(World& world, const CommandArgs& args) {
    const auto key = one_key(args);
    if (!key) {
        return std::unexpected(key.error());
    }
    world.resource<InputState>().press(*key);
    return CommandOutcome::proceed();
}

CommandResult key_up_command(World& world, const CommandArgs& args) {
    const auto key = one_key(args);
    if (!key) {
        return std::unexpected(key.error());
    }
    world.resource<InputState>().release(*key);
    return CommandOutcome::proceed();
}

// Down for exactly one tick: bound actions run once and it counts as held for this tick only.
CommandResult tap_command(World& world, const CommandArgs& args) {
    const auto key = one_key(args);
    if (!key) {
        return std::unexpected(key.error());
    }
    auto& state = world.resource<InputState>();
    if (world.resource<PendingKeyReleases>().keys.contains(*key)) {
        return CommandOutcome::proceed();  // tapped again before a tick saw the first tap: one press
    }
    if (state.down.contains(*key)) {
        const std::string name(engine_api::input_key_name(*key));
        return std::unexpected(args.failure("key `" + name + "` is already down (use `input.key_up " + name +
                                            "` first); a tap needs a key that is up"));
    }
    state.press(*key);
    world.resource<PendingKeyReleases>().keys.insert(*key);
    return CommandOutcome::proceed();
}

// `<command> <action> <key>` applied with InputActions::bind or unbind.
template <auto change>
CommandResult binding_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto id = parse_action(world, args);
    if (!id) {
        return std::unexpected(id.error());
    }
    const auto key = parse_key(args, 1);
    if (!key) {
        return std::unexpected(key.error());
    }
    if (const auto changed = (world.resource<InputActions>().*change)(*id, *key); !changed) {
        return std::unexpected(args.failure(changed.error()));
    }
    return CommandOutcome::proceed();
}

CommandResult list_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const auto& actions = world.resource<const InputActions>();
    for (const std::string& id : actions.ids()) {
        engine_core::log_info(world, "input action `" + id + "`: keys [" + actions.key_names(id) + "] -> `" +
                                         actions.command_line(id).value_or("(held only)") + "`");
    }
    return CommandOutcome::proceed();
}

template <bool wanted>
CommandResult assert_held_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto id = parse_action(world, args);
    if (!id) {
        return std::unexpected(id.error());
    }
    const auto& actions = world.resource<const InputActions>();
    if (actions.is_held(*id) == wanted) {
        return CommandOutcome::proceed();
    }
    const std::string keys = actions.key_names(*id);
    return std::unexpected(args.failure(wanted ? "action `" + *id + "` is not held (keys: " + keys +
                                                     "); hold one with `input.key_down <key>`"
                                               : "action `" + *id + "` is held (keys: " + keys + ")"));
}

}  // namespace

void install_key_commands(engine_api::App& app) {
    using engine_api::register_command;
    register_command(app, "input.key_down", "input.key_down <key>", &key_down_command);
    register_command(app, "input.key_up", "input.key_up <key>", &key_up_command);
    register_command(app, "input.tap", "input.tap <key>", &tap_command);
    register_command(app, "input.bind", "input.bind <action> <key>", &binding_command<&InputActions::bind>);
    register_command(app, "input.unbind", "input.unbind <action> <key>", &binding_command<&InputActions::unbind>);
    register_command(app, "input.list", "input.list", &list_command);
    register_command(app, "assert.input_held", "assert.input_held <action>", &assert_held_command<true>);
    register_command(app, "assert.input_not_held", "assert.input_not_held <action>", &assert_held_command<false>);
}

}  // namespace retreat::engine_input
