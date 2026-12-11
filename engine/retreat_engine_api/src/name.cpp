#include "retreat_engine_api/name.hpp"

namespace retreat::engine_api {

std::string namespaced_name(std::string_view parent, std::string_view child) {
    std::string result;
    result.reserve(parent.size() + 1 + child.size());
    result.append(parent);
    result.push_back(name_separator);
    result.append(child);
    return result;
}

}  // namespace retreat::engine_api
