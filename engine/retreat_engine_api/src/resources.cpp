#include "retreat_engine_api/resources.hpp"

#include <ranges>

namespace retreat::engine_api {

namespace detail {

void throw_missing_resource(std::string_view type_name) {
    std::string message = "resource `";
    message.append(type_name);
    message.append(
        "` is missing: insert it with App::insert_resource / World::insert_resource (or init_resource) in the "
        "install function of the module that owns it, and install that module before the systems that read it");
    throw FatalError(message);
}

}  // namespace detail

// Reverse insertion order: a resource may refer to ones inserted before it.
Resources::~Resources() {
    for (const std::type_index& key : std::views::reverse(order_)) {
        slots_.erase(key);
    }
}

}  // namespace retreat::engine_api
