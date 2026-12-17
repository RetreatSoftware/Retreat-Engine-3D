// What is looked at and how it is lit (Rust: camera.rs and render_smoothing.rs; the light commands are C++ only).
// Nothing here needs a GPU: it runs in servers and bots too.
//
// Cameras: `camera.set_position <name> <x> <y> <z>`, `camera.look_at <name> <x> <y> <z>`,
// `camera.set_fov <name> <degrees>`, `camera.view_entity <name> <entity> <azimuth_degrees> <elevation_degrees>
// <distance> <target_height>`. `camera.sync` writes each camera's Transform in PostUpdate, after every Update system
// that moves a camera.
// Look (scene_look.hpp): `camera.set_fog <name> <r> <g> <b> <start> <end>`, `camera.clear_fog <name>`,
// `camera.set_grading <name> <exposure> <post_saturation>`.
// Lights: `light.spawn_sun <name> <x> <y> <z> <illuminance>` (shines from there towards the origin),
// `light.spawn_point <name> <x> <y> <z> <lumens> <range>`, `light.set_color <name> <r> <g> <b>`,
// `light.set_intensity <name> <value>`, `light.set_shadows <name> <on|off>`, `light.remove <name>`,
// `light.set_ambient <r> <g> <b> <brightness>`.
// Smooth drawing: `render.smooth <name> <half_life> <snap_distance>`,
// `assert.drawn_position <name> <x> <y> <z> <tolerance>` (where the last frame drew it).
#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_core {

/// Where a camera stands that looks at `target` from `distance` away, `azimuth_degrees` around the up axis (0: on
/// the +Z side, 90: on the +X side) and `elevation_degrees` above the horizon.
[[nodiscard]] coresdk_math::Vec3 orbit_position(coresdk_math::Vec3 target, float azimuth_degrees,
                                                float elevation_degrees, float distance);

/// The part of a correction offset left after `seconds`; none when `half_life` is not above 0.
[[nodiscard]] coresdk_math::Vec3 faded(coresdk_math::Vec3 offset, float seconds, float half_life);
/// The offset after the simulation jumped by `jump`: what was drawn stays where it was, unless the jump is longer
/// than `snap_distance`.
[[nodiscard]] coresdk_math::Vec3 absorbed(coresdk_math::Vec3 offset, coresdk_math::Vec3 jump, float snap_distance);
/// The pose `fraction` of the way from one tick's to the next's (scale: the current one).
[[nodiscard]] engine_api::Transform between(const engine_api::Transform& previous, const engine_api::Transform& current,
                                            float fraction);

/// Requires install_engine_commands first (it declares `transform.propagate`).
void install_view(engine_api::App& app);
/// Part of install_view.
void install_render_smoothing(engine_api::App& app);

/// Where every smoothed, named entity is (by name: a rewind may give it another Entity), to take before a rewind.
[[nodiscard]] std::map<std::string, coresdk_math::Vec3> poses_before_correction(engine_api::World& world);
/// After the replay: turns each entity's jump into an offset that fades out.
void absorb_correction(engine_api::World& world, const std::map<std::string, coresdk_math::Vec3>& before);

}  // namespace retreat::engine_core
