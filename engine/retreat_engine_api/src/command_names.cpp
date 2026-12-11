#include "retreat_engine_api/command_names.hpp"

namespace retreat::engine_api {

std::expected<Entity, CommandError> find_unique_entity_by_name(World& world, const CommandArgs& args,
                                                               std::string_view name) {
    const auto found = world.find_by_name(name);
    if (!found) {
        return std::unexpected(args.failure(found.error().message));
    }
    return *found;
}

std::expected<void, CommandError> ensure_name_is_free_for_command(World& world, const CommandArgs& args,
                                                                  std::string_view name) {
    const auto free = world.ensure_name_is_free(name);
    if (!free) {
        return std::unexpected(args.failure(free.error().message));
    }
    return {};
}

}  // namespace retreat::engine_api
