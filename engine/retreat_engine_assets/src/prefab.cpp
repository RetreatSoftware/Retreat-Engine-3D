#include "retreat_engine_assets/prefab.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_api/art_zones.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/asset_commands.hpp"
#include "retreat_engine_assets/asset_path.hpp"
#include "retreat_engine_assets/asset_server.hpp"
#include "retreat_engine_core/asset_paths.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_assets {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::Entity;
using engine_api::HiddenByPrefab;
using engine_api::Transform;
using engine_api::World;
using engine_core::PendingCommandWork;

namespace {

constexpr std::array<std::string_view, 1> prefab_extensions{"json"};

struct PrefabInstance {
    PrefabState state = PrefabState::Loading;
    std::string path{};  // as written in the command
    std::string file{};  // normalized
    Entity placeholder{};
    bool holds_script = false;
    std::uint64_t epoch = 0;
    std::chrono::steady_clock::time_point started{};
    std::shared_ptr<PrefabSlot> slot{};
    /// The distinct part models, in the order their first part names them; `model_of[i]` is part i's.
    std::vector<std::shared_ptr<ModelSlot>> models{};
    std::vector<std::size_t> model_of{};
    std::size_t arrived = 0;
    /// Dies with the component, however the entity goes.
    std::shared_ptr<bool> ticket{};
};

struct LoadingPrefab {
    std::weak_ptr<bool> ticket{};
    Entity entity{};
    bool holds_script = false;
    std::uint64_t epoch = 0;
};

/// A resource.
struct PrefabLoads {
    std::vector<LoadingPrefab> loading{};  // in the order placed
    /// The epochs of the `prefab.wait_loaded` lines that are waiting.
    std::vector<std::uint64_t> waits{};
};

std::string_view word(PrefabState state) {
    switch (state) {
        case PrefabState::Loading:
            return "loading";
        case PrefabState::Shown:
            return "shown";
        case PrefabState::Missing:
            return "missing";
        case PrefabState::NotDrawn:
            return "not_drawn";
    }
    return "";
}

// A held script goes on; a background load counts as progress for a `prefab.wait_loaded` that may be waiting.
void finish_load(World& world, const PrefabInstance& instance) {
    auto& pending = world.resource<PendingCommandWork>();
    if (!instance.holds_script) {
        pending.note_progress();
    } else if (instance.epoch == pending.epoch()) {
        pending.finish();
    }
}

// The script fails whether it waited for this prefab or not: broken art must never pass a check unnoticed.
void fail_load(World& world, const PrefabInstance& instance, const std::string& message) {
    auto& pending = world.resource<PendingCommandWork>();
    if (!instance.holds_script) {
        engine_core::log_error(world, message);
        engine_core::fail_running_script(world, message);
    } else if (instance.epoch == pending.epoch()) {
        pending.fail(message);
    }
}

void request_parts(World& world, PrefabInstance& instance) {
    auto& server = world.resource<AssetServer>();
    std::vector<std::string> paths;
    for (const PrefabPartFile& part : instance.slot->file.parts) {
        const auto resolved = resolve_uri(instance.file, part.model);
        // A path that cannot be resolved is asked for as written: its load fails naming it.
        const std::string path = resolved ? *resolved : part.model;
        const auto found = std::ranges::find(paths, path);
        instance.model_of.push_back(static_cast<std::size_t>(found - paths.begin()));
        if (found == paths.end()) {
            paths.push_back(path);
            instance.models.push_back(server.request_model(path, ModelUse::PrefabPart));
        }
    }
}

void spawn_parts(World& world, Entity root, const PrefabInstance& instance) {
    const std::vector<PrefabPartFile>& parts = instance.slot->file.parts;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const Entity part = world.spawn();
        world.add<Transform>(part, parts[i].transform());
        world.set_parent(part, root);
        instantiate_model(world, part, "", instance.models[instance.model_of[i]]->data);
    }
}

/// Moves one loading prefab on. True when it is done loading (shown, missing or failed).
bool advance(World& world, Entity entity) {
    auto& instance = world.get<PrefabInstance>(entity);
    const std::string name(world.name_of(entity).value_or(""));
    if (instance.slot->state == AssetState::Loading) {
        return false;
    }
    if (instance.slot->state == AssetState::Failed) {
        if (instance.placeholder != Entity{} && instance.slot->missing) {
            engine_core::log_info(
                world, "prefab `" + name + "`: `" + instance.path + "` does not exist, the placeholder stays");
            instance.state = PrefabState::Missing;
            finish_load(world, instance);
            instance.slot.reset();
        } else {
            fail_load(world, instance,
                      "prefab `" + name + "` could not load `" + instance.path + "`: " + instance.slot->error);
            world.despawn(entity);
        }
        return true;
    }
    if (instance.models.empty()) {
        request_parts(world, instance);
        world.resource<PendingCommandWork>().note_progress();
        return false;
    }
    std::size_t arrived = 0;
    bool ready = true;
    for (const std::shared_ptr<ModelSlot>& model : instance.models) {
        std::string error;
        const AssetState state = loaded_state(*model, error);
        if (state == AssetState::Failed) {
            fail_load(world, instance,
                      std::format("prefab `{}` (`{}`) has a part that could not load: {}", name, instance.path, error));
            world.despawn(entity);
            return true;
        }
        ready = ready && state == AssetState::Ready;
        arrived += model->state == AssetState::Ready ? 1 : 0;
    }
    if (!ready) {
        // A part file arriving is progress even while a texture shared by every part is still on its way.
        if (arrived > instance.arrived) {
            instance.arrived = arrived;
            world.resource<PendingCommandWork>().note_progress();
        }
        return false;
    }
    spawn_parts(world, entity, instance);
    instance.state = PrefabState::Shown;
    if (instance.placeholder != Entity{} && world.is_alive(instance.placeholder)) {
        world.add<HiddenByPrefab>(instance.placeholder);
    }
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - instance.started;
    engine_core::log_info(world, std::format("prefab `{}` shown ({}) in {:.2f} s", name, instance.path, took.count()));
    finish_load(world, instance);
    // The parts hold what they draw. The prefab file stays held with its entity, as the Rust build's handle does.
    instance.models.clear();
    instance.model_of.clear();
    return true;
}

void advance_prefabs(World& world) {
    auto& loads = world.resource<PrefabLoads>();
    auto& pending = world.resource<PendingCommandWork>();
    std::erase_if(loads.loading, [&](const LoadingPrefab& load) {
        if (load.ticket.expired()) {
            // Despawned while loading: a script that waits for it stops waiting.
            if (load.holds_script && load.epoch == pending.epoch()) {
                pending.finish();
            }
            return true;
        }
        return advance(world, load.entity);
    });
    if (loads.loading.empty()) {
        for (const std::uint64_t epoch : std::exchange(loads.waits, {})) {
            if (epoch == pending.epoch()) {
                pending.finish();
            }
        }
    }
}

std::expected<Transform, engine_api::CommandError> parse_placement(const CommandArgs& args, std::size_t first) {
    constexpr std::array<std::string_view, 4> names{"x", "y", "z", "yaw_degrees"};
    std::array<float, 4> values{};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto value = args.parse<float>(first + i, names[i]);
        if (!value) {
            return std::unexpected(value.error());
        }
        values[i] = *value;
    }
    if (!std::ranges::all_of(values, [](float value) { return std::isfinite(value); })) {
        return std::unexpected(args.failure("position and yaw must be finite numbers"));
    }
    constexpr float radians_per_degree = 0.017453292519943295F;
    return Transform{
        .translation = {values[0], values[1], values[2]},
        .rotation = coresdk_math::quat_from_axis_angle({0.0F, 1.0F, 0.0F}, values[3] * radians_per_degree)};
}

/// `prefab.spawn*` (`replaces` false) and `prefab.replace*`.
CommandResult place(World& world, const CommandArgs& args, bool replaces, bool holds_script) {
    const std::size_t first = replaces ? 1 : 0;
    if (const auto count = args.expect_count(first + 6); !count) {
        return std::unexpected(count.error());
    }
    std::string placeholder_name;
    if (replaces) {
        const auto value = args.parse<std::string>(0, "placeholder");
        if (!value) {
            return std::unexpected(value.error());
        }
        placeholder_name = *value;
    }
    const auto name = args.parse<std::string>(first, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto path = args.parse<std::string>(first + 1, "path");
    if (!path) {
        return std::unexpected(path.error());
    }
    const auto transform = parse_placement(args, first + 2);
    if (!transform) {
        return std::unexpected(transform.error());
    }
    Entity placeholder{};
    if (replaces) {
        const auto found = engine_api::find_unique_entity_by_name(world, args, placeholder_name);
        if (!found) {
            return std::unexpected(found.error());
        }
        placeholder = *found;
    }
    std::string lowercase = *path;
    std::ranges::transform(lowercase, lowercase.begin(),
                           [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (!lowercase.ends_with(prefab_file_suffix)) {
        return std::unexpected(args.failure("`" + *path + "` is not a prefab; the file name must end in " +
                                            std::string(prefab_file_suffix)));
    }
    auto& server = world.resource<AssetServer>();
    const auto location =
        engine_core::resolve_asset_location(*path, "prefab", prefab_extensions, server.has_file_system());
    if (!location) {
        return std::unexpected(args.failure(location.error().message));
    }
    if (const auto free = engine_api::ensure_name_is_free_for_command(world, args, *name); !free) {
        return std::unexpected(free.error());
    }
    const auto entity = world.spawn_named(*name);
    if (!entity) {
        return std::unexpected(args.failure(entity.error().message));
    }
    world.add<Transform>(*entity, *transform);
    const bool drawn = !world.has_resource<engine_api::NothingDrawn>();
    PrefabInstance instance{.state = drawn ? PrefabState::Loading : PrefabState::NotDrawn,
                            .path = *path,
                            .file = location->path,
                            .placeholder = placeholder,
                            .holds_script = holds_script};
    if (drawn) {
        auto& pending = world.resource<PendingCommandWork>();
        if (holds_script) {
            pending.start();
        }
        instance.epoch = pending.epoch();
        instance.started = std::chrono::steady_clock::now();
        instance.slot = server.request_prefab(location->path);
        instance.ticket = std::make_shared<bool>(true);
        world.resource<PrefabLoads>().loading.push_back(
            {.ticket = instance.ticket, .entity = *entity, .holds_script = holds_script, .epoch = instance.epoch});
    }
    world.add<PrefabInstance>(*entity, std::move(instance));
    return CommandOutcome::proceed();
}

CommandResult spawn_command(World& world, const CommandArgs& args) {
    return place(world, args, false, true);
}
CommandResult replace_command(World& world, const CommandArgs& args) {
    return place(world, args, true, true);
}
CommandResult spawn_in_background_command(World& world, const CommandArgs& args) {
    return place(world, args, false, false);
}
CommandResult replace_in_background_command(World& world, const CommandArgs& args) {
    return place(world, args, true, false);
}

CommandResult wait_loaded_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    auto& loads = world.resource<PrefabLoads>();
    if (!loads.loading.empty()) {
        auto& pending = world.resource<PendingCommandWork>();
        pending.start();
        loads.waits.push_back(pending.epoch());
    }
    return CommandOutcome::proceed();
}

CommandResult assert_prefab_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto expected = args.parse<std::string>(1, "state");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    if (*expected != "shown" && *expected != "missing" && *expected != "not_drawn") {
        return std::unexpected(args.failure("state must be shown, missing or not_drawn, got `" + *expected + "`"));
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const auto* instance = world.try_get<PrefabInstance>(*entity);
    if (instance == nullptr) {
        return std::unexpected(args.failure("`" + *name + "` is not a prefab"));
    }
    if (word(instance->state) != *expected) {
        return std::unexpected(args.failure("prefab `" + *name + "` (" + instance->path + ") is " +
                                            std::string(word(instance->state)) + ", expected " + *expected));
    }
    return CommandOutcome::proceed();
}

}  // namespace

bool is_prefab_loading(World& world, Entity entity) {
    const auto* instance = world.try_get<PrefabInstance>(entity);
    return instance != nullptr && instance->state == PrefabState::Loading;
}

void forget_prefab(World& world, Entity entity) {
    const auto* instance = world.try_get<PrefabInstance>(entity);
    if (instance != nullptr && instance->state == PrefabState::Shown && instance->placeholder != Entity{}) {
        world.remove<HiddenByPrefab>(instance->placeholder);
    }
}

std::size_t prefab_count(World& world) {
    return world.resource<AssetServer>().loaded_prefab_count();
}

void install_prefabs(engine_api::App& app) {
    app.world().init_resource<PrefabLoads>();
    engine_api::register_command(app, "prefab.spawn", "prefab.spawn <name> <path> <x> <y> <z> <yaw_degrees>",
                                 &spawn_command);
    engine_api::register_command(app, "prefab.replace",
                                 "prefab.replace <placeholder> <name> <path> <x> <y> <z> <yaw_degrees>",
                                 &replace_command);
    engine_api::register_command(app, "prefab.spawn_in_background",
                                 "prefab.spawn_in_background <name> <path> <x> <y> <z> <yaw_degrees>",
                                 &spawn_in_background_command);
    engine_api::register_command(app, "prefab.replace_in_background",
                                 "prefab.replace_in_background <placeholder> <name> <path> <x> <y> <z> <yaw_degrees>",
                                 &replace_in_background_command);
    engine_api::register_command(app, "prefab.wait_loaded", "prefab.wait_loaded", &wait_loaded_command);
    engine_api::register_command(app, "assert.prefab", "assert.prefab <name> <shown|missing|not_drawn>",
                                 &assert_prefab_command);
    auto system = engine_api::system_desc(std::string(advance_prefabs_system), &advance_prefabs);
    system.after = {std::string(apply_loads_system)};
    app.add_system(engine_api::Schedule::PreUpdate, std::move(system));
}

}  // namespace retreat::engine_assets
