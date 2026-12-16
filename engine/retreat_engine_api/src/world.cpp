#include "retreat_engine_api/world.hpp"

#include <algorithm>

namespace retreat::engine_api {

Entity World::spawn() {
    return from_entt(registry().create());
}

std::expected<Entity, NameError> World::spawn_named(std::string_view name) {
    if (const auto free = ensure_name_is_free(name); !free) {
        return std::unexpected(free.error());
    }
    const Entity entity = spawn();
    if (const auto named = set_name(entity, name); !named) {
        static_cast<void>(despawn(entity));
        return std::unexpected(named.error());
    }
    return entity;
}

bool World::despawn(Entity entity) {
    if (!is_alive(entity)) {
        return false;
    }
    for (const Entity child : children_of(entity)) {
        despawn(child);
    }
    if (const Entity parent = parent_of(entity); !parent.is_null()) {
        std::erase(registry().get<Family>(to_entt(parent)).children, entity);
    }
    clear_name(entity);
    registry().destroy(to_entt(entity));
    return true;
}

void World::set_parent(Entity child, Entity parent) {
    require_alive(child, "set the parent of");
    require_alive(parent, "give a child to");
    for (Entity ancestor = parent; !ancestor.is_null(); ancestor = parent_of(ancestor)) {
        if (ancestor == child) {
            throw FatalError("cannot make " + describe(parent) + " the parent of " + describe(child) +
                             ": it is that entity or one of its descendants");
        }
    }
    if (const Entity old = parent_of(child); !old.is_null()) {
        std::erase(registry().get<Family>(to_entt(old)).children, child);
    }
    registry().get_or_emplace<Family>(to_entt(child)).parent = parent;
    registry().get_or_emplace<Family>(to_entt(parent)).children.push_back(child);
}

Entity World::parent_of(Entity entity) const {
    if (!is_alive(entity)) {
        return Entity{};
    }
    const Family* family = registry().try_get<Family>(to_entt(entity));
    return family == nullptr ? Entity{} : family->parent;
}

std::vector<Entity> World::children_of(Entity entity) const {
    if (!is_alive(entity)) {
        return {};
    }
    const Family* family = registry().try_get<Family>(to_entt(entity));
    return family == nullptr ? std::vector<Entity>{} : family->children;
}

bool World::is_alive(Entity entity) const {
    return !entity.is_null() && registry().valid(to_entt(entity));
}

std::size_t World::entity_count() const {
    const auto* entities = registry().storage<entt::entity>();
    return entities == nullptr ? 0U : entities->free_list();
}

std::expected<void, NameError> World::set_name(Entity entity, std::string_view name) {
    require_alive(entity, "name");
    if (name.empty()) {
        return std::unexpected(NameError{.code = NameErrorCode::Empty,
                                         .message = "an entity name cannot be empty; give it a name like `fox`"});
    }
    // Copy first: `name` may be a view of this entity's own current name, which clear_name frees.
    std::string owned(name);
    clear_name(entity);
    names_[owned].push_back(entity);
    name_order_.reset();
    registry().emplace_or_replace<Name>(to_entt(entity), Name{.value = std::move(owned)});
    return {};
}

void World::clear_name(Entity entity) {
    if (!is_alive(entity)) {
        return;
    }
    const Name* current = registry().try_get<Name>(to_entt(entity));
    if (current == nullptr) {
        return;
    }
    const auto holders = names_.find(current->value);
    if (holders != names_.end()) {
        std::vector<Entity>& list = holders->second;
        std::erase(list, entity);
        name_order_.reset();
        if (list.empty()) {
            names_.erase(holders);
        }
    }
    registry().remove<Name>(to_entt(entity));
}

std::optional<std::string_view> World::name_of(Entity entity) const {
    if (!is_alive(entity)) {
        return std::nullopt;
    }
    const Name* current = registry().try_get<Name>(to_entt(entity));
    if (current == nullptr) {
        return std::nullopt;
    }
    const auto holders = names_.find(current->value);
    return std::string_view(holders->first);
}

std::expected<Entity, NameError> World::find_by_name(std::string_view name) const {
    const auto holders = names_.find(name);
    if (holders == names_.end()) {
        return std::unexpected(
            NameError{.code = NameErrorCode::NotFound, .message = "no entity is named `" + std::string(name) + "`"});
    }
    if (holders->second.size() > 1) {
        return std::unexpected(NameError{.code = NameErrorCode::Ambiguous,
                                         .message = std::to_string(holders->second.size()) + " entities are named `" +
                                                    std::string(name) + "`; give each entity a unique Name"});
    }
    return holders->second.front();
}

std::expected<void, NameError> World::ensure_name_is_free(std::string_view name) const {
    if (name.empty()) {
        return std::unexpected(NameError{.code = NameErrorCode::Empty,
                                         .message = "an entity name cannot be empty; give it a name like `fox`"});
    }
    if (names_.contains(name)) {
        return std::unexpected(
            NameError{.code = NameErrorCode::Taken,
                      .message = "an entity is already named `" + std::string(name) + "`; choose another name"});
    }
    return {};
}

std::size_t World::named_entity_count() const {
    std::size_t total = 0;
    for (const auto& [name, holders] : names_) {
        total += holders.size();
    }
    return total;
}

std::shared_ptr<const World::NameOrder> World::name_order() {
    if (name_order_ == nullptr) {
        auto built = std::make_shared<NameOrder>();
        built->entities.reserve(names_.size());
        for (const auto& [name, holders] : names_) {
            for (const Entity entity : holders) {
                const auto index = static_cast<std::size_t>(entt::to_entity(to_entt(entity)));
                if (index >= built->rank_of_index.size()) {
                    built->rank_of_index.resize(index + 1, 0);
                }
                built->rank_of_index[index] = static_cast<std::uint32_t>(built->entities.size());
                built->entities.push_back(entity);
            }
        }
        name_order_ = std::move(built);
    }
    return name_order_;
}

void World::require_alive(Entity entity, std::string_view what) const {
    if (!is_alive(entity)) {
        throw FatalError("cannot " + std::string(what) +
                         " an entity that is null or was despawned; check World::is_alive first");
    }
}

std::string World::describe(Entity entity) const {
    if (!is_alive(entity)) {
        return "a despawned or null entity";
    }
    if (const auto name = name_of(entity)) {
        return "entity `" + std::string(*name) + "`";
    }
    return "an unnamed entity";
}

void World::throw_missing_component(Entity entity, std::string_view component_type) const {
    throw FatalError(describe(entity) + " has no component `" + std::string(component_type) +
                     "`; add it first or use try_get / has");
}

}  // namespace retreat::engine_api
