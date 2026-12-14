// How game code and modules ask for a camera (Rust: contract `game_camera.rs`). An entity with a `GameCamera` and a
// unique name is a perspective camera that looks from `position` at `target`. The engine draws with the first
// camera by name, which is also the sound listener; a module moves a camera by editing this component. There is no
// camera controller here: orbit, follow and first-person cameras are modules.
#pragma once

#include <expected>
#include <string>

#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

inline constexpr float min_fov_degrees = 1.0F;
inline constexpr float max_fov_degrees = 179.0F;
/// Field of view of `GameCamera::looking_at`.
inline constexpr float default_fov_degrees = 45.0F;

/// How a camera turns the scene into a picture. The product is 3D only, and perspective is the only mode.
struct CameraProjection {
    /// Vertical field of view.
    float fov_degrees = default_fov_degrees;

    [[nodiscard]] std::expected<void, std::string> validate() const;
    [[nodiscard]] bool operator==(const CameraProjection&) const = default;
};

struct GameCamera {
    coresdk_math::Vec3 position{};
    coresdk_math::Vec3 target{0.0F, 0.0F, -1.0F};
    /// Must not be parallel to the view.
    coresdk_math::Vec3 up{0.0F, 1.0F, 0.0F};
    CameraProjection projection{};

    [[nodiscard]] static GameCamera looking_at(coresdk_math::Vec3 position, coresdk_math::Vec3 target);
    /// Ok when the camera has a usable orientation, otherwise what is wrong. Commands check it before a change.
    [[nodiscard]] std::expected<void, std::string> validate() const;
    [[nodiscard]] bool operator==(const GameCamera&) const = default;
};

/// The camera that is drawn with and listened from: the first by name, or null when there is none. Its Entity is
/// the null entity when there is none.
struct ActiveCamera {
    Entity entity{};
    const GameCamera* camera = nullptr;
};
[[nodiscard]] ActiveCamera active_camera(World& world);

}  // namespace retreat::engine_api
