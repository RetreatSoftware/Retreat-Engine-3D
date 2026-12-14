#include "retreat_engine_api/art_zones.hpp"

#include <cstdint>
#include <set>
#include <string>

#include "retreat_engine_api/error.hpp"

namespace retreat::engine_api {

namespace {

std::set<std::uint32_t> root_named_entities(World& world) {
    std::set<std::uint32_t> roots;
    world.for_each_named_in_name_order<>([&](Entity entity) {
        if (world.parent_of(entity) == Entity{}) {
            roots.insert(entity.bits);
        }
    });
    return roots;
}

}  // namespace

void register_art_zone(World& world, std::string_view zone, ArtZoneHook place, ArtZoneHook freed) {
    if (place == nullptr || freed == nullptr) {
        throw FatalError(
            "art zone `" + std::string(zone) +
            "` needs both hooks (place and freed); give a function that does nothing for one it has no use for");
    }
    auto& registry = world.init_resource<ArtZoneRegistry>();
    const auto [entry, added] =
        registry.zones.try_emplace(std::string(zone), ArtZoneEntry{.place = place, .freed = freed});
    if (!added) {
        throw FatalError("art zone `" + std::string(zone) +
                         "` is registered twice; register each zone once (register_art_zone)");
    }
}

void place_in_art_zone(World& world, std::string_view zone, const std::function<void(World&)>& place) {
    const std::set<std::uint32_t> before = root_named_entities(world);
    place(world);
    for (const std::uint32_t bits : root_named_entities(world)) {
        const Entity entity{.bits = bits};
        if (!before.contains(bits) && !world.has<ArtZone>(entity)) {
            world.add<ArtZone>(entity, ArtZone{.zone = std::string(zone)});
        }
    }
}

}  // namespace retreat::engine_api
