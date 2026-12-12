// Scenes of the world tests and the step benchmark: lists of body descriptions, so a test can add them in any
// order. No gtest here (the benchmark includes it).
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_physics/world.hpp"

namespace retreat::engine_physics::test {

using coresdk_math::Quat;
using coresdk_math::Vec3;

[[nodiscard]] inline BodyDesc desc(std::string name, BodyKind kind, Shape shape, Vec3 position, Quat rotation = {}) {
    BodyDesc body;
    body.key = BodyKey(std::move(name));
    body.kind = kind;
    body.shape = shape;
    body.position = position;
    body.rotation = rotation;
    return body;
}

[[nodiscard]] inline BodyDesc fixed_box(std::string name, Vec3 position, Vec3 half, Quat rotation = {}) {
    return desc(std::move(name), BodyKind::Fixed, Shape::cuboid(half), position, rotation);
}

[[nodiscard]] inline BodyDesc cube(std::string name, Vec3 position, float size) {
    const float half = size * 0.5F;
    return desc(std::move(name), BodyKind::Dynamic, Shape::cuboid({half, half, half}), position);
}

// A floor whose top is at y = 0.
[[nodiscard]] inline BodyDesc floor_box() {
    return fixed_box("floor", {0.0F, -0.5F, 0.0F}, {20.0F, 0.5F, 20.0F});
}

// The sandbox scene of `physics_boxes.cmds`: a slab whose top is at 0, a fixed cube and three crates.
[[nodiscard]] inline std::vector<BodyDesc> boxes_scene() {
    BodyDesc ground = fixed_box("sandbox_ground", {}, {4.0F, 0.5F, 4.0F});
    ground.shape_offset = {0.0F, -0.5F, 0.0F};
    return {ground, fixed_box("sandbox_cube", {0.0F, 0.5F, 0.0F}, {0.5F, 0.5F, 0.5F}),
            cube("crate_top", {0.0F, 2.2F, 0.0F}, 0.5F), cube("crate_edge", {0.55F, 3.0F, 0.1F}, 0.6F),
            cube("crate_side", {-1.2F, 2.6F, -0.4F}, 0.4F)};
}

// `count` boxes of mixed sizes dropping into a walled pit; with `mixed`, every fifth is a ball.
[[nodiscard]] inline std::vector<BodyDesc> box_rain(int count, bool mixed) {
    constexpr float pit = 6.0F;
    std::vector<BodyDesc> bodies{fixed_box("floor", {0.0F, -0.5F, 0.0F}, {pit + 1.0F, 0.5F, pit + 1.0F}),
                                 fixed_box("wall_west", {-pit - 0.5F, 2.0F, 0.0F}, {0.5F, 2.0F, pit + 1.0F}),
                                 fixed_box("wall_east", {pit + 0.5F, 2.0F, 0.0F}, {0.5F, 2.0F, pit + 1.0F}),
                                 fixed_box("wall_north", {0.0F, 2.0F, -pit - 0.5F}, {pit, 2.0F, 0.5F}),
                                 fixed_box("wall_south", {0.0F, 2.0F, pit + 0.5F}, {pit, 2.0F, 0.5F})};
    std::uint32_t random = 12345;
    const auto next = [&random] {  // a fixed LCG, 0 to 1
        random = (random * 1664525U) + 1013904223U;
        return static_cast<float>(random >> 8) / 16777216.0F;
    };
    constexpr int per_side = 10;
    for (int i = 0; i < count; ++i) {
        const int column = i % per_side;
        const int row = (i / per_side) % per_side;
        const int layer = i / (per_side * per_side);
        const float x = -4.95F + (static_cast<float>(column) * 1.1F) + (next() * 0.2F);
        const float y = 1.0F + (static_cast<float>(layer) * 1.2F) + (next() * 0.2F);
        const float z = -4.95F + (static_cast<float>(row) * 1.1F) + (next() * 0.2F);
        const float size = 0.3F + (next() * 0.4F);
        BodyDesc body = cube("rain_" + std::to_string(i), {x, y, z}, size);
        if (mixed && i % 5 == 4) {
            body.shape = Shape::ball(size * 0.5F);
        }
        bodies.push_back(body);
    }
    return bodies;
}

// Capsules tumbling over a step and a rotated ramp, with a character among them and a bouncy ball: the code
// the box scenes do not reach.
[[nodiscard]] inline std::vector<BodyDesc> capsule_scene() {
    std::vector<BodyDesc> bodies{floor_box(), fixed_box("step", {3.0F, 0.1F, 0.0F}, {0.5F, 0.1F, 2.0F}),
                                 fixed_box("ramp", {8.0F, 1.0F, 0.0F}, {3.0F, 0.1F, 2.0F},
                                           coresdk_math::quat_from_axis_angle({0.0F, 0.0F, 1.0F}, 0.4F))};
    for (int i = 0; i < 6; ++i) {
        const float x = -4.0F + (0.35F * static_cast<float>(i));
        bodies.push_back(desc("capsule_" + std::to_string(i), BodyKind::Dynamic, Shape::capsule(0.3F, 0.15F),
                              {x, 0.8F + (0.4F * static_cast<float>(i)), 0.1F * static_cast<float>(i % 3)},
                              coresdk_math::quat_from_axis_angle({1.0F, 0.0F, 0.0F}, 0.3F * static_cast<float>(i))));
    }
    bodies.push_back(desc("walker", BodyKind::Character, Shape::capsule(0.6F, 0.3F), {-6.0F, 0.92F, 0.0F}));
    BodyDesc bouncy = desc("bouncy", BodyKind::Dynamic, Shape::ball(0.25F), {6.0F, 4.0F, 0.0F});
    bouncy.restitution = 0.9F;
    bodies.push_back(bouncy);
    return bodies;
}

}  // namespace retreat::engine_physics::test
