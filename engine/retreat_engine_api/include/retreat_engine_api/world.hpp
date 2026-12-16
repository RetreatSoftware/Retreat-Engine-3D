// The World: entities, their components, names and resources. The only door to EnTT.
//
// DECISION (E1, 2026-12-11; deviates from plan section 3 "EnTT never in headers"): EnTT is included by this
// header because component access is a template over user types, and hiding the storage behind a pimpl would need
// a hand-written type-erased ECS. What is kept: no EnTT type appears in any public signature, modules never
// include <entt/...>, and every accessor goes through the one private `registry()` so hooks, change tracking
// and snapshot registration have one place to land. Every repository that links retreat_engine_api must pin
// the same EnTT version (vcpkg baseline): two EnTT versions in one program would be an ODR violation.
//
// Determinism rules for users of this class:
//  - Storage order (for_each_unordered, EnTT pools) depends on history. Anything that changes simulation state
//    iterates with for_each_named_in_name_order.
//  - Entity bits are not a key (entity.hpp).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <entt/entity/registry.hpp>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "retreat_engine_api/entity.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/name.hpp"
#include "retreat_engine_api/resources.hpp"
#include "retreat_engine_api/type_name.hpp"

namespace retreat::engine_api {

class World {
public:
    World() = default;
    // Neither copied nor moved: resources and systems hold references into it.
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;
    ~World() = default;

    // ---- entities ----
    [[nodiscard]] Entity spawn();
    // A named entity; fails (Taken, Empty) and spawns nothing when the name is not free.
    [[nodiscard]] std::expected<Entity, NameError> spawn_named(std::string_view name);
    // Returns false when `entity` was not alive. Frees its name. Its children are despawned first, depth first in
    // child order (as Bevy), and it leaves its parent's list.
    bool despawn(Entity entity);
    [[nodiscard]] bool is_alive(Entity entity) const;
    [[nodiscard]] std::size_t entity_count() const;

    // ---- hierarchy ----
    // `child` becomes the last child of `parent` (leaving an earlier parent). FatalError on a dead entity, or when
    // `parent` is `child` or one of its descendants.
    void set_parent(Entity child, Entity parent);
    // The null entity when there is none.
    [[nodiscard]] Entity parent_of(Entity entity) const;
    // In the order they were attached; a copy, so the caller may spawn and despawn while walking it.
    [[nodiscard]] std::vector<Entity> children_of(Entity entity) const;

    // ---- names ----
    // Gives the entity this name (replacing its old one). Does not check uniqueness: commands call
    // ensure_name_is_free first. Empty names are refused.
    [[nodiscard]] std::expected<void, NameError> set_name(Entity entity, std::string_view name);
    void clear_name(Entity entity);
    // Valid while this entity keeps this name (it points into the name index, whose nodes never move).
    [[nodiscard]] std::optional<std::string_view> name_of(Entity entity) const;
    // The one entity with this name: NotFound when none, Ambiguous when several.
    [[nodiscard]] std::expected<Entity, NameError> find_by_name(std::string_view name) const;
    // Fails with Taken when any entity has this name.
    [[nodiscard]] std::expected<void, NameError> ensure_name_is_free(std::string_view name) const;
    [[nodiscard]] std::size_t named_entity_count() const;

    // ---- components ----
    // Adds the component, or replaces the entity's existing one. FatalError on a dead entity.
    // Name is owned by the World (set_name). Empty types are tags: `has` works, `get` does not.
    template <class T, class... Args>
    void add(Entity entity, Args&&... args) {
        check_component_type<T>();
        require_alive(entity, "add a component to");
        registry().template emplace_or_replace<T>(to_entt(entity), std::forward<Args>(args)...);
        ++components_added_;
    }

    template <class T>
    bool remove(Entity entity) {
        check_component_type<T>();
        if (!is_alive(entity)) {
            return false;
        }
        return registry().template remove<T>(to_entt(entity)) > 0;
    }

    template <class T>
    [[nodiscard]] bool has(Entity entity) const {
        using C = std::remove_cv_t<T>;
        return is_alive(entity) && registry().template all_of<C>(to_entt(entity));
    }

    // `T` may be const-qualified. nullptr when the entity is dead or lacks the component.
    template <class T>
    [[nodiscard]] T* try_get(Entity entity) {
        using C = std::remove_cv_t<T>;
        check_data_component<C>();
        if (!is_alive(entity)) {
            return nullptr;
        }
        return registry().template try_get<C>(to_entt(entity));
    }

    // FatalError naming the entity and the component type when missing: a system that needs it has a bug.
    template <class T>
    [[nodiscard]] T& get(Entity entity) {
        T* found = try_get<T>(entity);
        if (found == nullptr) {
            throw_missing_component(entity, type_name<std::remove_cv_t<T>>());
        }
        return *found;
    }

    // ---- iteration ----
    // Calls fn(Entity, Ts&...) for every NAMED entity that has all of Ts, ordered by name (byte order; entities
    // sharing a name, which is only ever transient, in the order they got it). The one iteration simulation code
    // uses. Entities without a Name are skipped, so give simulation entities names. `fn` may spawn, despawn,
    // add and remove: the list is fixed first, and an entity that died or lost a component meanwhile is skipped.
    // BUT a `Ts&` already passed to `fn` is invalid once `fn` removes any component of that type or despawns any
    // entity that has it (EnTT moves the pool's last element into the hole): after such a change re-fetch with try_get.
    template <class... Ts, class Fn>
    void for_each_named_in_name_order(Fn&& fn) {
        (check_data_component<std::remove_cv_t<Ts>>(), ...);
        // Systems run every tick and most match a handful of the thousands of named entities (often none), so this
        // costs about the matches, not the names (the crawler's mines: 5 ms a tick spent listing names before).
        std::size_t fewest = 0;
        if constexpr (sizeof...(Ts) > 0) {
            fewest = std::min({count<std::remove_cv_t<Ts>>()...});
            if (fewest == 0) {
                return;  // nothing matches, so `fn` never runs and cannot make something match
            }
        }
        // The list of this call: held here, so a name set or cleared by `fn` does not change it.
        const std::shared_ptr<const NameOrder> order = name_order();
        const auto visit = [&](Entity entity) {
            if (has_all<Ts...>(entity)) {
                fn(entity, *try_get<Ts>(entity)...);
            }
        };
        std::size_t next = 0;
        if constexpr (sizeof...(Ts) > 0) {
            if (fewest * 4 < order->entities.size()) {
                const std::uint64_t added_before = components_added_;
                for (const std::uint32_t rank : matching_ranks<std::remove_cv_t<Ts>...>(*order)) {
                    visit(order->entities[rank]);
                    next = rank + std::size_t{1};
                    if (components_added_ != added_before) {
                        break;  // `fn` added a component: a later entity may match now, so look at every one
                    }
                }
                if (components_added_ == added_before) {
                    return;
                }
            }
        }
        for (; next < order->entities.size(); ++next) {
            visit(order->entities[next]);
        }
    }

    // Storage order: depends on history, so NEVER for anything that changes simulation state (drawing,
    // statistics, tests). `fn` must not spawn, despawn, add or remove a component of Ts.
    template <class... Ts, class Fn>
    void for_each_unordered(Fn&& fn) {
        static_assert(sizeof...(Ts) > 0, "name at least one component type");
        (check_data_component<std::remove_cv_t<Ts>>(), ...);
        registry().template view<std::remove_cv_t<Ts>...>().each(
            [&fn](entt::entity entity, Ts&... components) { fn(from_entt(entity), components...); });
    }

    // Every entity that has `T` (a tag too), in storage order: collect, then decide an order if it matters.
    template <class T>
    [[nodiscard]] std::vector<Entity> holders_of() {
        check_component_type<T>();
        std::vector<Entity> holders;
        for (const entt::entity entity : registry().template view<T>()) {
            holders.push_back(from_entt(entity));
        }
        return holders;
    }

    template <class T>
    [[nodiscard]] std::size_t count() {
        return registry().template storage<std::remove_cv_t<T>>().size();
    }

    // ---- resources (resources.hpp) ----
    template <class T>
    T& insert_resource(T value) {
        return resources_.insert<T>(std::move(value));
    }
    template <class T>
    T& init_resource() {
        return resources_.init<T>();
    }
    // `T` may be const-qualified: resource<const FixedTime>() is read-only. FatalError when missing.
    template <class T>
    [[nodiscard]] T& resource() {
        return resources_.get<T>();
    }
    template <class T>
    [[nodiscard]] T* try_resource() {
        return resources_.try_get<T>();
    }
    template <class T>
    [[nodiscard]] bool has_resource() {
        return resources_.contains<T>();
    }
    // Destroys the resource of type `T`; true if there was one.
    template <class T>
    bool remove_resource() {
        return resources_.remove<T>();
    }

private:
    // Every named entity in name order (entities sharing a name in the order they got it), and each one's place in
    // it by entity index.
    struct NameOrder {
        std::vector<Entity> entities;
        std::vector<std::uint32_t> rank_of_index;
    };
    // Built from the name index when a name changed since the last call.
    [[nodiscard]] std::shared_ptr<const NameOrder> name_order();
    // The places, ascending, of the named entities that have all of Ts.
    template <class... Ts>
    [[nodiscard]] std::vector<std::uint32_t> matching_ranks(const NameOrder& order) {
        std::vector<std::uint32_t> ranks;
        for (const entt::entity entity : registry().template view<Ts...>()) {
            const auto index = static_cast<std::size_t>(entt::to_entity(entity));
            if (index < order.rank_of_index.size()) {
                const std::uint32_t rank = order.rank_of_index[index];
                if (rank < order.entities.size() && order.entities[rank] == from_entt(entity)) {
                    ranks.push_back(rank);
                }
            }
        }
        std::ranges::sort(ranks);  // places are distinct: a total order
        return ranks;
    }

    template <class T>
    static constexpr void check_component_type() {
        static_assert(!std::is_same_v<std::remove_cv_t<T>, Name>,
                      "Name is owned by World: use set_name, clear_name, name_of, find_by_name");
        static_assert(!std::is_const_v<T> && !std::is_reference_v<T>, "a component type is a plain object type");
    }
    template <class T>
    static constexpr void check_data_component() {
        static_assert(!std::is_same_v<T, Name>, "Name is owned by World: use name_of");
        static_assert(!std::is_empty_v<T>, "a tag (empty) component can be added and tested with has<T>, not read");
    }
    template <class... Ts>
    [[nodiscard]] bool has_all(Entity entity) const {
        if constexpr (sizeof...(Ts) == 0) {
            return is_alive(entity);
        } else {
            return is_alive(entity) && registry().template all_of<std::remove_cv_t<Ts>...>(to_entt(entity));
        }
    }

    // The hierarchy links of one entity; only World edits them, so both directions stay in step.
    struct Family {
        Entity parent{};
        std::vector<Entity> children{};
    };

    static entt::entity to_entt(Entity entity) {
        return entt::entity{entity.bits};
    }
    static Entity from_entt(entt::entity entity) {
        return Entity{.bits = static_cast<std::uint32_t>(entity)};
    }

    // The one door to EnTT's registry.
    entt::registry& registry() {
        return registry_;
    }
    [[nodiscard]] const entt::registry& registry() const {
        return registry_;
    }

    void require_alive(Entity entity, std::string_view what) const;
    [[noreturn]] void throw_missing_component(Entity entity, std::string_view component_type) const;
    [[nodiscard]] std::string describe(Entity entity) const;

    entt::registry registry_;
    // Name -> entities having it, sorted by byte order of the name (std::string compares unsigned bytes).
    std::map<std::string, std::vector<Entity>, std::less<>> names_;
    // Null after a name changed.
    std::shared_ptr<const NameOrder> name_order_;
    // Counts World::add calls, for a name-order walk to see that its callback added something.
    std::uint64_t components_added_ = 0;
    // Declared last: destroyed first.
    Resources resources_;
};

}  // namespace retreat::engine_api
