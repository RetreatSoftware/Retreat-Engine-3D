// Commands address entities by their `Name`. These helpers are the one place a command looks a name up or checks that
// one is free, so every command applies the same rule: a name is unique (port of the Rust `entity_names.rs`). The
// errors are command failures (`args.failure`), so a script's failure line names the command.
#pragma once

#include <expected>
#include <string_view>

#include "retreat_engine_api/command_args.hpp"
#include "retreat_engine_api/entity.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

// The one entity named `name`. Fails when there is none, or more than one (the command could otherwise act on the
// wrong entity). Do not keep the result across ticks: keep the name.
[[nodiscard]] std::expected<Entity, CommandError> find_unique_entity_by_name(World& world, const CommandArgs& args,
                                                                             std::string_view name);

// Fails when an entity is already named `name`. Commands that create named entities call it first.
[[nodiscard]] std::expected<void, CommandError> ensure_name_is_free_for_command(World& world, const CommandArgs& args,
                                                                                std::string_view name);

}  // namespace retreat::engine_api
