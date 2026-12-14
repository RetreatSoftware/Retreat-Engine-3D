#include "tally.hpp"

#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/retired.hpp"

namespace retreat::sandbox {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;

struct Tally {
    std::int64_t total = 0;

    static constexpr engine_api::NetStateInfo net{.id = "sandbox.tally"};
    static void net_fields(auto& self, auto&& field) {
        field("total", self.total);
    }
};

Tally* find_tally(World& world, const std::string& name) {
    const auto entity = world.find_by_name(name);
    // A removed counter is retired, not gone, until the rollback window ends: it is not there any more.
    return entity && !world.has<engine_api::RetiredEntity>(*entity) ? world.try_get<Tally>(*entity) : nullptr;
}

CommandResult add_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto amount = args.parse<std::int64_t>(1, "amount");
    if (!amount) {
        return std::unexpected(amount.error());
    }
    Tally* tally = find_tally(world, *name);
    if (tally == nullptr) {
        // A counter never takes over another object's name (a client sends this command).
        if (!world.ensure_name_is_free(*name)) {
            return std::unexpected(args.failure(
                std::format("`{}` is taken by an entity that is not a counter (or was just removed)", *name)));
        }
        const engine_api::Entity entity = world.spawn();
        if (!world.set_name(entity, *name)) {
            return std::unexpected(args.failure(std::format("`{}` is not a usable name", *name)));
        }
        world.add<Tally>(entity);
        tally = world.try_get<Tally>(entity);
    }
    constexpr std::int64_t highest = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t lowest = std::numeric_limits<std::int64_t>::min();
    if ((*amount > 0 && tally->total > highest - *amount) || (*amount < 0 && tally->total < lowest - *amount)) {
        return std::unexpected(args.failure(std::format("`{}` would overflow", *name)));
    }
    tally->total += *amount;
    return CommandOutcome::proceed();
}

CommandResult assert_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto expected = args.parse<std::int64_t>(1, "total");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const Tally* tally = find_tally(world, *name);
    if (tally == nullptr) {
        return std::unexpected(args.failure(std::format("there is no counter `{}`", *name)));
    }
    if (tally->total != *expected) {
        return std::unexpected(
            args.failure(std::format("counter `{}` is {}, expected {}", *name, tally->total, *expected)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_absent_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    if (const Tally* tally = find_tally(world, *name)) {
        return std::unexpected(args.failure(std::format("counter `{}` exists with {}", *name, tally->total)));
    }
    return CommandOutcome::proceed();
}

}  // namespace

void install_tally(engine_api::App& app) {
    engine_api::register_net_state<Tally>(app.world());
    engine_api::register_command(app, "sandbox.tally_add", "sandbox.tally_add <name> <amount>", &add_command);
    engine_api::allow_client_command(app, "sandbox.tally_add");
    engine_api::register_command(app, "assert.tally", "assert.tally <name> <total>", &assert_command);
    engine_api::register_command(app, "assert.tally_absent", "assert.tally_absent <name>", &assert_absent_command);
}

}  // namespace retreat::sandbox
