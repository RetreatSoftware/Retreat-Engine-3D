#include "retreat_engine_api/game_camera.hpp"

#include <cmath>
#include <string>
#include <string_view>

#include "retreat_engine_api/number_text.hpp"

namespace retreat::engine_api {

namespace {

using coresdk_math::Vec3;

// Smallest distance between position and target, and smallest sine of the angle between view and up.
constexpr float min_geometry = 1.0e-4F;

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// As Rust prints a Vec3.
std::string text(Vec3 v) {
    return "[" + display_number(v.x) + ", " + display_number(v.y) + ", " + display_number(v.z) + "]";
}

}  // namespace

std::expected<void, std::string> CameraProjection::validate() const {
    if (!std::isfinite(fov_degrees)) {
        return std::unexpected("camera fov must be a finite number, got " + display_number(fov_degrees));
    }
    if (!(fov_degrees >= min_fov_degrees && fov_degrees <= max_fov_degrees)) {
        return std::unexpected("camera fov must be from " + display_number(min_fov_degrees) + " to " +
                               display_number(max_fov_degrees) + " degrees, got " + display_number(fov_degrees));
    }
    return {};
}

GameCamera GameCamera::looking_at(Vec3 position, Vec3 target) {
    return {.position = position, .target = target};
}

std::expected<void, std::string> GameCamera::validate() const {
    if (!finite(position) || !finite(target) || !finite(up)) {
        return std::unexpected("camera values must be finite numbers, got position " + text(position) + ", target " +
                               text(target) + ", up " + text(up));
    }
    if (const auto checked = projection.validate(); !checked) {
        return checked;
    }
    const Vec3 view = target - position;
    if (coresdk_math::length(view) < min_geometry) {
        return std::unexpected("camera position " + text(position) + " and target " + text(target) +
                               " are the same point; move one of them");
    }
    if (coresdk_math::length(up) < min_geometry) {
        return std::unexpected("camera up must not be the zero vector");
    }
    const Vec3 cross = coresdk_math::cross(coresdk_math::normalize_or(view, {}), coresdk_math::normalize_or(up, {}));
    if (coresdk_math::length(cross) < min_geometry) {
        return std::unexpected("camera up " + text(up) + " is parallel to the view direction " + text(view) +
                               "; pick another up");
    }
    return {};
}

ActiveCamera active_camera(World& world) {
    ActiveCamera found;
    std::string_view first;
    world.for_each_unordered<const GameCamera>([&](Entity entity, const GameCamera& camera) {
        // A camera without a name is never used, as in the Rust build.
        const auto name = world.name_of(entity);
        if (name && (found.camera == nullptr || *name < first)) {
            first = *name;
            found = {.entity = entity, .camera = &camera};
        }
    });
    return found;
}

}  // namespace retreat::engine_api
