// The lights of one frame as the renderer takes them (plain lists, no World), and the pure rules of which lamps are
// drawn and where the sun's shadow cascades lie. The numbers and formulas are Bevy 0.20's, so a scene looks as in
// the Rust build.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_render {

/// Bevy's default camera exposure (EV100 9.7): turns lux, lumens and cd/m^2 into picture values.
inline constexpr float camera_ev100 = 9.7F;
[[nodiscard]] float exposure_of(float ev100);

struct SceneCamera {
    coresdk_math::Vec3 eye{};
    coresdk_math::Vec3 target{0.0F, 0.0F, -1.0F};
    coresdk_math::Vec3 up{0.0F, 1.0F, 0.0F};
    float fov_y_degrees = 45.0F;
    float near_plane = 0.1F;
    float far_plane = 1000.0F;
};

struct SunLight {
    /// Unit length, from a surface to the sun.
    coresdk_math::Vec3 to_sun{0.0F, 1.0F, 0.0F};
    /// Linear color times illuminance (lux).
    coresdk_math::Vec3 color{};
    bool shadows = false;
    float depth_bias = 0.02F;
    float normal_bias = 1.8F;
};

struct LampLight {
    coresdk_math::Vec3 position{};
    /// Linear color times luminous intensity (lumens / 4 pi).
    coresdk_math::Vec3 color{};
    float range = 20.0F;
    float radius = 0.0F;
    bool shadows = false;
    float depth_bias = 0.08F;
    float normal_bias = 0.6F;
    float near_plane = 0.1F;
};

struct SceneLights {
    /// Linear color times brightness (cd/m^2).
    coresdk_math::Vec3 ambient{};
    std::vector<SunLight> suns{};
    std::vector<LampLight> lamps{};
};

/// Which lamps are drawn (indices into `lamps`), at most `limit`: only lamps whose sphere of light touches what the
/// camera sees (width over height = `aspect`), the ones nearest the camera first (ties keep the order given).
[[nodiscard]] std::vector<std::size_t> pick_lamps(const SceneCamera& camera, float aspect,
                                                  std::span<const LampLight> lamps, std::size_t limit);

/// Bevy's cascade defaults.
inline constexpr std::uint32_t max_cascades = 4;
inline constexpr float cascade_min_distance = 0.1F;
inline constexpr float cascade_max_distance = 150.0F;
inline constexpr float cascade_first_far_bound = 10.0F;
inline constexpr float cascade_overlap = 0.2F;

struct Cascade {
    /// World to the cascade's clip space, column major. Depth is 1 nearest the sun and 0 farthest.
    std::array<float, 16> clip_from_world{};
    float far_bound = 0.0F;
    /// World units a texel covers.
    float texel_size = 0.0F;
};

/// The sun's `count` (1 to max_cascades) cascades over the camera's view, `tile_size` texels a side.
[[nodiscard]] std::vector<Cascade> sun_cascades(const SceneCamera& camera, float aspect, coresdk_math::Vec3 to_sun,
                                                std::uint32_t count, std::uint32_t tile_size);

/// The six faces of a point light's shadow: which way each looks. `right` is forward x up. The shader picks a face
/// by the largest axis of the direction, in this order: +X, -X, +Y, -Y, +Z, -Z.
struct CubeFace {
    coresdk_math::Vec3 forward{};
    coresdk_math::Vec3 up{};
    coresdk_math::Vec3 right{};
};
[[nodiscard]] const std::array<CubeFace, 6>& cube_faces();

}  // namespace retreat::engine_render
