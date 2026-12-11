#include "retreat_engine_physics_spike/scenes.hpp"

namespace retreat::physics {
namespace {

BodyDesc fixed_box(const char* name, Vec3 position, Vec3 half) {
    return {.name = name,
            .kind = BodyKind::Fixed,
            .shape = Shape::cuboid(half),
            .shape_offset = {},
            .position = position,
            .rotation = {}};
}

BodyDesc cube(const std::string& name, Vec3 position, float size) {
    return {.name = name,
            .kind = BodyKind::Dynamic,
            .shape = Shape::cuboid({size / 2.0F, size / 2.0F, size / 2.0F}),
            .shape_offset = {},
            .position = position,
            .rotation = {}};
}

}  // namespace

BoxesScene physics_boxes_scene() {
    BoxesScene scene;
    BodyDesc ground = fixed_box("sandbox_ground", {}, {4.0F, 0.5F, 4.0F});
    ground.shape_offset = {0.0F, -0.5F, 0.0F};
    scene.world.add(ground);
    scene.world.add(fixed_box("sandbox_cube", {0.0F, 0.5F, 0.0F}, {0.5F, 0.5F, 0.5F}));
    scene.crate_top = scene.world.add(cube("crate_top", {0.0F, 2.2F, 0.0F}, 0.5F));
    scene.crate_edge = scene.world.add(cube("crate_edge", {0.55F, 3.0F, 0.1F}, 0.6F));
    scene.crate_side = scene.world.add(cube("crate_side", {-1.2F, 2.6F, -0.4F}, 0.4F));
    return scene;
}

World box_rain_scene(int count, bool mixed) {
    World world;
    constexpr float pit = 6.0F;
    world.add(fixed_box("floor", {0.0F, -0.5F, 0.0F}, {pit + 1.0F, 0.5F, pit + 1.0F}));
    world.add(fixed_box("wall_west", {-pit - 0.5F, 2.0F, 0.0F}, {0.5F, 2.0F, pit + 1.0F}));
    world.add(fixed_box("wall_east", {pit + 0.5F, 2.0F, 0.0F}, {0.5F, 2.0F, pit + 1.0F}));
    world.add(fixed_box("wall_north", {0.0F, 2.0F, -pit - 0.5F}, {pit, 2.0F, 0.5F}));
    world.add(fixed_box("wall_south", {0.0F, 2.0F, pit + 0.5F}, {pit, 2.0F, 0.5F}));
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
        const Vec3 position{-4.95F + (static_cast<float>(column) * 1.1F) + (next() * 0.2F),
                            1.0F + (static_cast<float>(layer) * 1.2F) + (next() * 0.2F),
                            -4.95F + (static_cast<float>(row) * 1.1F) + (next() * 0.2F)};
        const float size = 0.3F + (next() * 0.4F);
        BodyDesc desc = cube("rain_" + std::to_string(i), position, size);
        if (mixed && i % 5 == 4) {
            desc.shape = Shape::ball(size / 2.0F);
        }
        world.add(desc);
    }
    return world;
}

}  // namespace retreat::physics
