#include "retreat_engine_platform/snapshot.hpp"

#include <algorithm>
#include <cctype>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_platform/render_host.hpp"

namespace retreat::engine_platform {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::World;

std::expected<std::string, std::string> snapshot_file_name(std::string_view name) {
    const auto is_valid_char = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-';
    };
    if (name.empty() || !std::ranges::all_of(name, is_valid_char)) {
        return std::unexpected("snapshot name `" + std::string(name) +
                               "` is invalid; use only letters, digits, `_` and `-` (the file becomes " +
                               std::string(snapshot_directory) + "/<name>.png)");
    }
    return std::string(snapshot_directory) + "/" + std::string(name) + ".png";
}

namespace {

// `snapshot <name>`: asks for a picture of the next frame. The GPU read-back finishes on this or a later frame; the
// script waits (PendingCommandWork) until the PNG is stored.
CommandResult snapshot_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    // Checked on every target, so a script valid in the browser is valid natively.
    if (const auto file = snapshot_file_name(*name); !file) {
        return std::unexpected(args.failure(file.error()));
    }
    const auto& host = world.resource<const RenderHost>();
    if (host.device == nullptr) {
        return std::unexpected(
            args.failure("snapshot `" + *name +
                         "`: this app draws nothing (it was started with --no-render, so it has no GPU); "
                         "start it without --no-render"));
    }
    world.resource<engine_core::PendingCommandWork>().start();
    world.resource<SnapshotRequests>().pending.push_back(*name);
    return CommandOutcome::proceed();
}

}  // namespace

void install_snapshot_command(engine_api::App& app) {
    app.world().init_resource<SnapshotRequests>();
    engine_api::register_command(app, "snapshot", "snapshot <name>", &snapshot_command);
}

}  // namespace retreat::engine_platform
