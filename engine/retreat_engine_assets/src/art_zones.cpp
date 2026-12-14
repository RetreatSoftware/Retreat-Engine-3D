#include "retreat_engine_assets/art_zones.hpp"

#include <algorithm>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_assets/prefab.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_assets {

using engine_api::ArtLoadingHold;
using engine_api::ArtZone;
using engine_api::ArtZoneRegistry;
using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::Entity;
using engine_api::KeptArtZones;
using engine_api::RequiredArtZones;
using engine_api::WantedArtZones;
using engine_api::World;
using engine_core::PendingCommandWork;

namespace {

/// A resource: the pending work the hold started, to finish when it ends.
struct ArtHoldWork {
    bool holding = false;
    std::uint64_t epoch = 0;
};

std::string_view word(ArtZoneStatus status) {
    switch (status) {
        case ArtZoneStatus::Unplaced:
            return "unplaced";
        case ArtZoneStatus::Loading:
            return "loading";
        case ArtZoneStatus::Ready:
            return "ready";
    }
    return "";
}

std::vector<Entity> roots_of(World& world, std::string_view zone) {
    std::vector<Entity> roots;
    for (const Entity entity : world.holders_of<ArtZone>()) {
        if (world.get<ArtZone>(entity).zone == zone) {
            roots.push_back(entity);
        }
    }
    std::ranges::sort(roots, {}, &Entity::bits);
    return roots;
}

void free_zone(World& world, const std::string& zone) {
    auto& entry = world.resource<ArtZoneRegistry>().zones.at(zone);
    entry.placed = false;
    const std::vector<Entity> art = roots_of(world, zone);
    for (const Entity entity : art) {
        forget_prefab(world, entity);
        world.despawn(entity);
    }
    engine_core::log_info(world, "art zone `" + zone + "` freed (" + std::to_string(art.size()) + " roots)");
    entry.freed(world, zone);
}

void place_zone(World& world, const std::string& zone) {
    auto& entry = world.resource<ArtZoneRegistry>().zones.at(zone);
    entry.placed = true;
    engine_core::log_info(world, "art zone `" + zone + "` placed");
    const engine_api::ArtZoneHook place = entry.place;
    engine_api::place_in_art_zone(world, zone, [place, &zone](World& into) { place(into, zone); });
}

void stream(World& world) {
    if (world.has_resource<engine_api::NothingDrawn>()) {
        return;
    }
    std::vector<std::pair<std::string, bool>> zones;
    for (const auto& [zone, entry] : world.resource<ArtZoneRegistry>().zones) {
        zones.emplace_back(zone, entry.placed);
    }
    if (zones.empty()) {
        return;
    }
    const ArtZonePlan plan = plan_art_zones(zones, world.resource<WantedArtZones>(), world.resource<RequiredArtZones>(),
                                            world.resource<KeptArtZones>());
    for (const std::string& zone : plan.free) {
        free_zone(world, zone);
    }
    for (const std::string& zone : plan.place) {
        place_zone(world, zone);
    }
}

void update_hold(World& world) {
    const bool needed =
        !world.has_resource<engine_api::NothingDrawn>() &&
        hold_needed(
            world.resource<RequiredArtZones>(),
            [&world](std::string_view zone) { return world.resource<ArtZoneRegistry>().zones.contains(zone); },
            [&world](std::string_view zone) { return art_zone_status(world, zone); });
    auto& work = world.resource<ArtHoldWork>();
    if (needed == work.holding) {
        return;
    }
    work.holding = needed;
    auto& pending = world.resource<PendingCommandWork>();
    if (needed) {
        engine_core::log_info(world, "art loading hold on: a required art zone is not drawn yet");
        world.insert_resource(ArtLoadingHold{});
        pending.start();
        work.epoch = pending.epoch();
    } else {
        engine_core::log_info(world, "art loading hold off");
        world.remove_resource<ArtLoadingHold>();
        if (work.epoch == pending.epoch()) {
            pending.finish();
        }
    }
}

void stream_and_hold(World& world) {
    stream(world);
    update_hold(world);
}

std::expected<std::string, engine_api::CommandError> registered_zone(World& world, const CommandArgs& args) {
    const auto zone = args.parse<std::string>(0, "zone");
    if (!zone) {
        return std::unexpected(zone.error());
    }
    const auto& zones = world.resource<ArtZoneRegistry>().zones;
    if (!zones.contains(*zone)) {
        std::string names;
        for (const auto& [id, entry] : zones) {
            names += (names.empty() ? "\"" : ", \"") + id + "\"";
        }
        return std::unexpected(args.failure("`" + *zone + "` is not a registered art zone; the zones are [" + names +
                                            "] (register_art_zone)"));
    }
    return *zone;
}

CommandResult keep_or_release(World& world, const CommandArgs& args, bool keep) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto zone = registered_zone(world, args);
    if (!zone) {
        return std::unexpected(zone.error());
    }
    auto& kept = world.resource<KeptArtZones>().zones;
    if (keep) {
        kept.insert(*zone);
    } else {
        kept.erase(*zone);
    }
    return CommandOutcome::proceed();
}

CommandResult keep_command(World& world, const CommandArgs& args) {
    return keep_or_release(world, args, true);
}
CommandResult release_command(World& world, const CommandArgs& args) {
    return keep_or_release(world, args, false);
}

CommandResult status_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(0); !count) {
        return std::unexpected(count.error());
    }
    const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
    for (const auto& [zone, entry] : world.resource<ArtZoneRegistry>().zones) {
        engine_core::log_info(world, "art-zone " + zone + " " + std::string(word(art_zone_status(world, zone))) +
                                         " wanted=" + flag(world.resource<WantedArtZones>().is_wanted(zone)) +
                                         " required=" + flag(world.resource<RequiredArtZones>().zones.contains(zone)) +
                                         " kept=" + flag(world.resource<KeptArtZones>().zones.contains(zone)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_art_zone_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto zone = registered_zone(world, args);
    if (!zone) {
        return std::unexpected(zone.error());
    }
    const auto expected = args.parse<std::string>(1, "status");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    if (*expected != "unplaced" && *expected != "loading" && *expected != "ready") {
        return std::unexpected(args.failure("status must be unplaced, loading or ready, got `" + *expected + "`"));
    }
    const std::string_view actual = word(art_zone_status(world, *zone));
    if (actual != *expected) {
        return std::unexpected(
            args.failure("art zone `" + *zone + "` is " + std::string(actual) + ", expected " + *expected));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_art_loading_hold_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto expected = args.parse<std::string>(0, "on|off");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    if (*expected != "on" && *expected != "off") {
        return std::unexpected(args.failure("expected on or off, got `" + *expected + "`"));
    }
    const std::string actual = world.has_resource<ArtLoadingHold>() ? "on" : "off";
    if (actual != *expected) {
        return std::unexpected(args.failure("the art loading hold is " + actual + ", expected " + *expected));
    }
    return CommandOutcome::proceed();
}

}  // namespace

ArtZonePlan plan_art_zones(const std::vector<std::pair<std::string, bool>>& zones, const WantedArtZones& wanted,
                           const RequiredArtZones& required, const KeptArtZones& kept) {
    ArtZonePlan plan;
    for (const auto& [zone, placed] : zones) {
        const bool want = wanted.is_wanted(zone) || required.zones.contains(zone) || kept.zones.contains(zone);
        if (want && !placed) {
            plan.place.push_back(zone);
        } else if (!want && placed) {
            plan.free.push_back(zone);
        }
    }
    return plan;
}

bool hold_needed(const RequiredArtZones& required, const std::function<bool(std::string_view)>& registered,
                 const std::function<ArtZoneStatus(std::string_view)>& status) {
    return std::ranges::any_of(required.zones, [&](const std::string& zone) {
        return registered(zone) && status(zone) != ArtZoneStatus::Ready;
    });
}

ArtZoneStatus art_zone_status(World& world, std::string_view zone) {
    const auto& zones = world.resource<ArtZoneRegistry>().zones;
    const auto entry = zones.find(zone);
    if (entry == zones.end() || !entry->second.placed) {
        return ArtZoneStatus::Unplaced;
    }
    const bool loading = std::ranges::any_of(roots_of(world, zone),
                                             [&world](Entity entity) { return is_prefab_loading(world, entity); });
    return loading ? ArtZoneStatus::Loading : ArtZoneStatus::Ready;
}

void install_art_zones(engine_api::App& app) {
    World& world = app.world();
    world.init_resource<ArtZoneRegistry>();
    world.init_resource<WantedArtZones>();
    world.init_resource<RequiredArtZones>();
    world.init_resource<KeptArtZones>();
    world.init_resource<ArtHoldWork>();
    const std::string set(engine_api::art_zone_set);
    app.declare_set(engine_api::Schedule::Update, engine_api::SetDesc{.id = set, .after = {}, .before = {}});
    auto system = engine_api::system_desc(std::string(stream_art_zones_system), &stream_and_hold);
    system.after = {set};
    app.add_system(engine_api::Schedule::Update, std::move(system));
    engine_api::register_command(app, "art_zone.keep", "art_zone.keep <zone>", &keep_command);
    engine_api::register_command(app, "art_zone.release", "art_zone.release <zone>", &release_command);
    engine_api::register_command(app, "art_zone.status", "art_zone.status", &status_command);
    engine_api::register_command(app, "assert.art_zone", "assert.art_zone <zone> <unplaced|loading|ready>",
                                 &assert_art_zone_command);
    engine_api::register_command(app, "assert.art_loading_hold", "assert.art_loading_hold <on|off>",
                                 &assert_art_loading_hold_command);
}

}  // namespace retreat::engine_assets
