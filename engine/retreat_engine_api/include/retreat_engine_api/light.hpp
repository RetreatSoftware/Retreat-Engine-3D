// Lights, in the units of the Rust build (Bevy): games keep their numbers. Colors are sRGB 0-1. A directional light
// shines along its entity's Transform -Z; a point light sits at its entity's place. Ambient light is a resource.
// The engine draws up to `max_directional_lights` suns (the first by name that casts shadows casts them) and
// `max_point_lights` point lights (the ones nearest the camera win), of which `max_shadowed_point_lights` cast
// shadows. Local to the picture: lights are not simulation state.
#pragma once

#include <cstddef>

#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_api {

inline constexpr std::size_t max_directional_lights = 4;
inline constexpr std::size_t max_point_lights = 64;
inline constexpr std::size_t max_shadowed_point_lights = 2;

/// Lux of Bevy's default directional light (ambient daylight).
inline constexpr float default_illuminance_lux = 10'000.0F;
/// Lumens of Bevy's default point light.
inline constexpr float default_point_lumens = 1'000'000.0F;
/// cd/m^2 of Bevy's default ambient light.
inline constexpr float default_ambient_brightness = 80.0F;

struct DirectionalLight {
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    float illuminance = default_illuminance_lux;
    bool shadows = false;
    float shadow_depth_bias = 0.02F;
    float shadow_normal_bias = 1.8F;
};

struct PointLight {
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    /// Lumens.
    float intensity = default_point_lumens;
    /// Nothing farther than this is lit.
    float range = 20.0F;
    /// Size of the source: widens highlights.
    float radius = 0.0F;
    bool shadows = false;
    float shadow_depth_bias = 0.08F;
    float shadow_normal_bias = 0.6F;
    /// Nothing nearer to the light than this casts a shadow.
    float shadow_near = 0.1F;
};

/// A resource.
struct GlobalAmbientLight {
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    float brightness = default_ambient_brightness;
};

}  // namespace retreat::engine_api
