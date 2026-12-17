// How the picture looks beyond its lights (Rust: Bevy's `DistanceFog`, `ColorGrading` and `ClearColor`), with Bevy's
// math and defaults. A game sets these at run time: fog and grading are components on the camera entity (the drawn
// camera is the first `GameCamera` by name), the clear color is a resource. Without them the picture is as if they
// were not there. Sun, ambient and point lights are in light.hpp. Colors are sRGB 0-1. Local to the picture: not
// simulation state. Of Bevy's grading only the global exposure and post saturation exist, and fog is linear without
// sun scattering. Custom material shaders are neither fogged nor graded, and the UI is drawn over both.
#pragma once

#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_api {

/// Linear distance fog over every standard material (lit, unlit, transparent), before tone mapping: none up to
/// `start` metres from the camera, complete from `end`, which must be farther than `start` (as in Bevy, not checked).
/// Add it to fog the camera's view, remove it to clear it.
struct DistanceFog {
    coresdk_math::Vec3 color{1.0F, 1.0F, 1.0F};
    /// Scales the whole effect: 0 is no fog.
    float alpha = 1.0F;
    float start = 0.0F;
    float end = 100.0F;
};

/// Grading of everything a standard material draws.
struct ColorGrading {
    /// Stops added before tone mapping (the light is multiplied by 2^exposure).
    float exposure = 0.0F;
    /// Saturation after tone mapping: 1 is unchanged, 0 grey.
    float post_saturation = 1.0F;
};

/// A resource: the background where nothing is drawn. Fog and grading leave it alone. The default is Bevy's.
struct ClearColor {
    coresdk_math::Vec3 color{43.0F / 255.0F, 44.0F / 255.0F, 47.0F / 255.0F};
};

}  // namespace retreat::engine_api
