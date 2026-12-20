// The components a rollback restores. Simulation state kept in components is registered here once
// (`register_rollback_component<T>(world, "module.thing")`), and every snapshot (client prediction) then carries it:
// a restore gives each live entity exactly the registered components it had at the capture.
//
// Rules: `T` is a plain copyable value (no `Entity` or pointer fields); the id is unique and greppable; an entity
// despawned after the capture is not brought back by this (retired.hpp says how to remove things).
#pragma once

#include <any>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

struct RollbackComponent {
    const void* type = nullptr;  // identifies T, to catch two types registered with one id
    std::any (*capture)(World&) = nullptr;
    void (*restore)(World&, const std::any&) = nullptr;
};

// A resource. Ordered by id, so capture and restore walk it the same way on every machine.
struct RollbackComponents {  // NOLINT(bugprone-exception-escape): the implicit move of std::map may allocate
    std::map<std::string, RollbackComponent, std::less<>> by_id;
};

// Only the components that some entity held; sorted by id.
struct ComponentsSnapshot {  // NOLINT(bugprone-exception-escape): the implicit move of its vector may allocate
    // The ids are the registry's own keys (map nodes never move), so a capture copies no string; a snapshot is only
    // restored into the world that made it.
    std::vector<std::pair<std::string_view, std::any>> values;
};

[[nodiscard]] ComponentsSnapshot capture_rollback_components(World& world);
void restore_rollback_components(World& world, const ComponentsSnapshot& snapshot);

// Used by register_rollback_component. FatalError when `id` is taken by another type.
void add_rollback_component(World& world, std::string_view id, const RollbackComponent& component);

namespace detail {

template <class T>
struct RollbackOf {
    static constexpr char type_tag = 0;
    using Saved = std::conditional_t<std::is_empty_v<T>, std::vector<Entity>, std::vector<std::pair<Entity, T>>>;

    // An empty value (no components of this type) is returned as an empty `std::any`: a snapshot then holds nothing
    // for it, and a restore removes every holder.
    static std::any capture(World& world) {
        Saved saved;
        for (const Entity entity : world.holders_of<T>()) {
            if constexpr (std::is_empty_v<T>) {
                saved.push_back(entity);
            } else {
                saved.emplace_back(entity, world.get<T>(entity));
            }
        }
        if (saved.empty()) {
            return {};
        }
        return saved;
    }

    static void restore(World& world, const std::any& value) {
        for (const Entity entity : world.holders_of<T>()) {
            world.remove<T>(entity);
        }
        if (!value.has_value()) {
            return;
        }
        for (const auto& saved : std::any_cast<const Saved&>(value)) {
            if constexpr (std::is_empty_v<T>) {
                if (world.is_alive(saved)) {
                    world.add<T>(saved);
                }
            } else if (world.is_alive(saved.first)) {
                world.add<T>(saved.first, saved.second);
            }
        }
    }
};

}  // namespace detail

template <class T>
void register_rollback_component(World& world, std::string_view id) {
    using Of = detail::RollbackOf<T>;
    add_rollback_component(world, id, {.type = &Of::type_tag, .capture = &Of::capture, .restore = &Of::restore});
}

}  // namespace retreat::engine_api
