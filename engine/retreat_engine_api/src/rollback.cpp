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
        snapshot.values.emplace_back(id, component.capture(world));
    }
    return snapshot;
}

void restore_rollback_components(World& world, const ComponentsSnapshot& snapshot) {
    const auto& registry = world.init_resource<RollbackComponents>();
    for (const auto& [id, value] : snapshot.values) {
        const auto found = registry.by_id.find(id);
        if (found == registry.by_id.end()) {
            throw FatalError("a snapshot holds `" + id + "`, which this world never registered");
        }
        found->second.restore(world, value);
    }
}

}  // namespace retreat::engine_api
