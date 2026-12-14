// Frustum culling of bounding spheres. Pure: the mesh scene applies it to the main pass only (a mesh outside the
// view may still cast a shadow into it, so shadow casters are never culled by the camera).
#pragma once

#include <array>
#include <glm/glm.hpp>

namespace retreat::engine_render {

/// The six planes (xyz: inward unit normal, w: distance) of a view with depth 0..1.
struct Frustum {
    std::array<glm::vec4, 6> planes{};
};

[[nodiscard]] inline Frustum frustum_of(const glm::mat4& clip_from_world) {
    const glm::mat4 rows = glm::transpose(clip_from_world);
    Frustum out{
        {rows[3] + rows[0], rows[3] - rows[0], rows[3] + rows[1], rows[3] - rows[1], rows[2], rows[3] - rows[2]}};
    for (glm::vec4& plane : out.planes) {
        const float length = glm::length(glm::vec3(plane));
        if (length > 0.0F) {
            plane /= length;
        }
    }
    return out;
}

/// The radius a sphere of `radius` has after `model`: never too small, also for a sheared transform.
[[nodiscard]] inline float transformed_radius(const glm::mat4& model, float radius) {
    const glm::vec3 x(model[0]);
    const glm::vec3 y(model[1]);
    const glm::vec3 z(model[2]);
    return radius * glm::sqrt(glm::dot(x, x) + glm::dot(y, y) + glm::dot(z, z));
}

[[nodiscard]] inline bool sphere_in_frustum(const Frustum& frustum, const glm::vec3& center, float radius) {
    for (const glm::vec4& plane : frustum.planes) {
        if (glm::dot(glm::vec3(plane), center) + plane.w < -radius) {
            return false;
        }
    }
    return true;
}

}  // namespace retreat::engine_render
