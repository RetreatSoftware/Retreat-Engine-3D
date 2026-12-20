#include "retreat_engine_api/rollback.hpp"

#include "retreat_engine_api/error.hpp"

namespace retreat::engine_api {

void add_rollback_component(World& world, std::string_view id, const RollbackComponent& component) {
    auto& registry = world.init_resource<RollbackComponents>();
    const auto [found, added] = registry.by_id.try_emplace(std::string(id), component);
    if (!added && found->second.type != component.type) {
        throw FatalError("two rollback component types are registered as `" + std::string(id) +
                         "`; give each its own id");
    }
}

ComponentsSnapshot capture_rollback_components(World& world) {
    ComponentsSnapshot snapshot;
    for (const auto& [id, component] : world.init_resource<RollbackComponents>().by_id) {
        std::any value = component.capture(world);
        if (value.has_value()) {
            snapshot.values.emplace_back(std::string_view(id), std::move(value));
        }
    }
    return snapshot;
}

void restore_rollback_components(World& world, const ComponentsSnapshot& snapshot) {
    const auto& registry = world.init_resource<RollbackComponents>();
    for (const auto& [id, value] : snapshot.values) {
        if (!registry.by_id.contains(id)) {
            throw FatalError("a snapshot holds `" + std::string(id) + "`, which this world never registered");
        }
    }
    // Every registered component is restored: one the snapshot does not hold had no holder at the capture.
    static const std::any nothing;
    auto saved = snapshot.values.begin();
    for (const auto& [id, component] : registry.by_id) {
        if (saved != snapshot.values.end() && saved->first == id) {
            component.restore(world, saved->second);
            ++saved;
        } else {
            component.restore(world, nothing);
        }
    }
}

}  // namespace retreat::engine_api
