#include "retreat_engine_core/platform_install.hpp"

#include <algorithm>
#include <format>
#include <string>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/platform_link.hpp"
#include "retreat_engine_core/engine_log.hpp"

namespace retreat::engine_core {
namespace {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::PlatformKindCount;
using engine_api::PlatformLink;
using engine_api::PlatformStats;
using engine_api::World;

CommandResult status_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    std::string calls;
    for (const auto& [kind, count] : world.resource<PlatformStats>().by_kind) {
        calls += std::format(" {}={}/{}", kind, count.ok, count.failed);
    }
    log_info(world, std::format("platform linked={} calls(ok/failed):{}", world.resource<PlatformLink>().is_linked(),
                                calls.empty() ? " none" : calls));
    return CommandOutcome::proceed();
}

CommandResult assert_replies_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto kind = args.parse<std::string>(0, "kind");
    if (!kind) {
        return std::unexpected(kind.error());
    }
    const auto least = args.parse<std::uint64_t>(1, "ok at least");
    if (!least) {
        return std::unexpected(least.error());
    }
    if (std::ranges::find(engine_api::platform_call_kinds, *kind) == engine_api::platform_call_kinds.end()) {
        std::string names;
        for (const std::string_view name : engine_api::platform_call_kinds) {
            names += (names.empty() ? "" : ", ") + std::string(name);
        }
        return std::unexpected(args.failure(std::format("unknown call kind `{}`; one of {}", *kind, names)));
    }
    const PlatformKindCount count = world.resource<PlatformStats>().of_kind(*kind);
    if (count.ok < *least) {
        return std::unexpected(args.failure(std::format("{} `{}` calls succeeded ({} failed), expected at least {}",
                                                        count.ok, *kind, count.failed, *least)));
    }
    return CommandOutcome::proceed();
}

void install(engine_api::App& app) {
    engine_api::add_platform_contract(app);
    engine_api::register_command(app, "platform.status", "platform.status", &status_command);
    engine_api::register_command(app, "assert.platform_replies", "assert.platform_replies <kind> <ok at least>",
                                 &assert_replies_command);
}

}  // namespace

void install_engine_platform(engine_api::App& app) {
    app.install("engine.platform", &install);
}

}  // namespace retreat::engine_core
