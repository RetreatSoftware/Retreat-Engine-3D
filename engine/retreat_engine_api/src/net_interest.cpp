#include "retreat_engine_api/net_interest.hpp"

#include <cmath>

namespace retreat::engine_api {

bool is_interesting(const std::optional<ZonePosition>& entity, const std::optional<ZonePosition>& viewer,
                    std::optional<float> radius, bool already_seen) {
    if (!entity.has_value()) {
        return true;
    }
    if (!viewer.has_value() || entity->zone != viewer->zone) {
        return false;
    }
    if (!radius.has_value()) {
        return true;
    }
    const float reach = already_seen ? *radius * (1.0F + interest_hysteresis) : *radius;
    const coresdk_math::Vec3 apart = entity->position - viewer->position;
    return std::sqrt(coresdk_math::dot(apart, apart)) <= reach;
}

}  // namespace retreat::engine_api
