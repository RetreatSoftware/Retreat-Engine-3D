// Names. Commands and scripts address entities by name, so a name is the stable key of an entity: the
// simulation orders by it (World::for_each_named_in_name_order), never by Entity bits.
//
// Rule (ported from the Rust build, entity_names.rs): names are meant to be unique. The world does NOT forbid
// two entities with one name, because the Rust build has legitimate transient duplicates (a retired body keeps
// its name for 512 ticks). Instead `find_by_name` fails with Ambiguous when two share a name, and every
// command that creates a named entity calls `World::ensure_name_is_free` first (`spawn_named` does).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace retreat::engine_api {

// The component. Owned by World: set it with World::set_name, read it with World::name_of.
struct Name {
    std::string value;
};

enum class NameErrorCode : std::uint8_t { Empty, NotFound, Taken, Ambiguous };

struct NameError {
    NameErrorCode code = NameErrorCode::NotFound;
    std::string message;
};

inline constexpr char name_separator = '/';

// `<parent>/<child>`: how a model's glTF nodes are named (`fox/b_Head_05`), because glTF files name nodes
// freely and a node can share the model's own name.
[[nodiscard]] std::string namespaced_name(std::string_view parent, std::string_view child);

}  // namespace retreat::engine_api
