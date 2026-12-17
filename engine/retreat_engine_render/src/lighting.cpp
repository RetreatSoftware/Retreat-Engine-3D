#include "retreat_engine_render/lighting.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace retreat::engine_render {

namespace {

using coresdk_math::Vec3;

glm::vec3 to_glm(Vec3 v) {
    return {v.x, v.y, v.z};
}

// The camera's frustum corners at distance `depth` in front of it, in view space (z = -depth).
std::array<glm::vec3, 4> corners_at(float depth, float fov_y_degrees, float aspect) {
    const float half_height = depth * std::tan(glm::radians(fov_y_degrees) * 0.5F);
    const float half_width = half_height * aspect;
    return {glm::vec3(half_width, -half_height, -depth), glm::vec3(half_width, half_height, -depth),
            glm::vec3(-half_width, half_height, -depth), glm::vec3(-half_width, -half_height, -depth)};
}

}  // namespace

float linear_fog_amount(float distance, float start, float end, float alpha) {
    return alpha * (1.0F - std::clamp((end - distance) / (end - start), 0.0F, 1.0F));
}

float grading_exposure_scale(float stops) {
    return std::pow(2.0F, stops);
}

Vec3 post_saturated(Vec3 color, float saturation) {
    const float grey = (0.2126F * color.x) + (0.7152F * color.y) + (0.0722F * color.z);
    return (Vec3{grey, grey, grey} * (1.0F - saturation)) + (color * saturation);
}

float exposure_of(float ev100) {
    return std::exp2(-ev100) / 1.2F;
}

std::vector<std::size_t> pick_lamps(const SceneCamera& camera, float aspect, std::span<const LampLight> lamps,
                                    std::size_t limit) {
    const glm::mat4 view = glm::lookAtRH(to_glm(camera.eye), to_glm(camera.target), to_glm(camera.up));
    const float tan_y = std::tan(glm::radians(camera.fov_y_degrees) * 0.5F);
    const float tan_x = tan_y * aspect;
    // Distance of a view-space point outside the side plane |x| <= tan * depth.
    const float scale_x = 1.0F / std::sqrt(1.0F + (tan_x * tan_x));
    const float scale_y = 1.0F / std::sqrt(1.0F + (tan_y * tan_y));
    std::vector<std::pair<float, std::size_t>> seen;
    for (std::size_t i = 0; i < lamps.size(); ++i) {
        const glm::vec3 at = glm::vec3(view * glm::vec4(to_glm(lamps[i].position), 1.0F));
        const float depth = -at.z;
        const float range = lamps[i].range;
        if (depth + range < camera.near_plane || depth - range > camera.far_plane ||
            (std::abs(at.x) - (tan_x * depth)) * scale_x > range ||
            (std::abs(at.y) - (tan_y * depth)) * scale_y > range) {
            continue;
        }
        seen.emplace_back(glm::dot(at, at), i);
    }
    std::ranges::stable_sort(seen, {}, [](const auto& lamp) { return lamp.first; });
    if (seen.size() > limit) {
        seen.resize(limit);
    }
    std::vector<std::size_t> picked;
    picked.reserve(seen.size());
    for (const auto& [distance, index] : seen) {
        picked.push_back(index);
    }
    return picked;
}

std::vector<Cascade> sun_cascades(const SceneCamera& camera, float aspect, Vec3 to_sun, std::uint32_t count,
                                  std::uint32_t tile_size) {
    count = std::clamp(count, 1U, max_cascades);
    // The light's own axes: -z is the way the light travels.
    const glm::vec3 back = glm::normalize(to_glm(to_sun));
    const glm::vec3 helper = std::abs(back.y) > 0.999F ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const glm::vec3 right = glm::normalize(glm::cross(helper, back));
    const glm::vec3 above = glm::cross(back, right);
    const glm::mat3 world_from_light(right, above, back);
    const glm::mat3 light_from_world = glm::transpose(world_from_light);
    const glm::mat4 world_from_view =
        glm::inverse(glm::lookAtRH(to_glm(camera.eye), to_glm(camera.target), to_glm(camera.up)));

    std::vector<Cascade> cascades;
    const float ratio =
        count > 1 ? std::pow(cascade_max_distance / cascade_first_far_bound, 1.0F / static_cast<float>(count - 1))
                  : 1.0F;
    float previous_far = 0.0F;
    for (std::uint32_t i = 0; i < count; ++i) {
        const float far =
            count == 1 ? cascade_max_distance : cascade_first_far_bound * std::pow(ratio, static_cast<float>(i));
        const float near = i == 0 ? cascade_min_distance : (1.0F - cascade_overlap) * previous_far;
        previous_far = far;

        std::array<glm::vec3, 8> corners{};
        const auto near_corners = corners_at(near, camera.fov_y_degrees, aspect);
        const auto far_corners = corners_at(far, camera.fov_y_degrees, aspect);
        std::ranges::copy(near_corners, corners.begin());
        std::ranges::copy(far_corners, corners.begin() + 4);
        glm::vec3 low(std::numeric_limits<float>::max());
        glm::vec3 high(std::numeric_limits<float>::lowest());
        for (const glm::vec3& corner : corners) {
            const glm::vec3 in_light = light_from_world * glm::vec3(world_from_view * glm::vec4(corner, 1.0F));
            low = glm::min(low, in_light);
            high = glm::max(high, in_light);
        }
        // The larger of the slice's body diagonal and far diagonal, a whole number, so it does not shimmer.
        const float body = glm::dot(corners[0] - corners[6], corners[0] - corners[6]);
        const float plane = glm::dot(corners[4] - corners[6], corners[4] - corners[6]);
        const float diameter = std::ceil(std::sqrt(std::max(body, plane)));
        const float texel = diameter / static_cast<float>(tile_size);
        // Snapped to whole texels; z is the slice's face nearest the sun.
        const glm::vec3 center(std::floor(0.5F * (low.x + high.x) / texel) * texel,
                               std::floor(0.5F * (low.y + high.y) / texel) * texel, high.z);
        glm::mat4 cascade_from_world(light_from_world);
        cascade_from_world[3] = glm::vec4(-center, 1.0F);
        glm::mat4 clip_from_cascade(1.0F);
        clip_from_cascade[0][0] = 2.0F / diameter;
        clip_from_cascade[1][1] = 2.0F / diameter;
        clip_from_cascade[2][2] = 1.0F / (high.z - low.z);
        clip_from_cascade[3] = glm::vec4(0.0F, 0.0F, 1.0F, 1.0F);
        const glm::mat4 clip_from_world = clip_from_cascade * cascade_from_world;
        Cascade cascade{.far_bound = far, .texel_size = texel};
        std::memcpy(cascade.clip_from_world.data(), glm::value_ptr(clip_from_world), sizeof(cascade.clip_from_world));
        cascades.push_back(cascade);
    }
    return cascades;
}

const std::array<CubeFace, 6>& cube_faces() {
    static const std::array<CubeFace, 6> faces = [] {
        const auto face = [](Vec3 forward, Vec3 up) {
            return CubeFace{.forward = forward, .up = up, .right = coresdk_math::cross(forward, up)};
        };
        return std::array<CubeFace, 6>{face({1, 0, 0}, {0, 1, 0}), face({-1, 0, 0}, {0, 1, 0}),
                                       face({0, 1, 0}, {0, 0, 1}), face({0, -1, 0}, {0, 0, -1}),
                                       face({0, 0, 1}, {0, 1, 0}), face({0, 0, -1}, {0, 1, 0})};
    }();
    return faces;
}

}  // namespace retreat::engine_render
