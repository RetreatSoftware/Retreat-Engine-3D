// The tiled-floor seam: nothing may catch on the side face of the next box of a floor.
//
// There is no solver yet, so `slide` is a minimal one: it only removes the velocity each contact forbids
// (speculative: may close the gap, not cross it) and keeps the slight sag a soft solver leaves. That sag is
// what makes an unfiltered narrow phase pick the next box's side face.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_engine_physics/broad_phase.hpp"
#include "retreat_engine_physics/contact_cache.hpp"
#include "test_scene.hpp"

namespace {

using namespace retreat::engine_physics;
using retreat::coresdk_math::half_pi;
using retreat::coresdk_math::max_of;
using retreat::coresdk_math::Quat;
using retreat::coresdk_math::quat_from_axis_angle;
using retreat::coresdk_math::Vec3;
using test::add;
using test::body;

constexpr float tick = 1.0F / 64.0F;
constexpr float sag = 0.002F;

// A floor of 5 x 5 tiles of 2 m, top at y = 0. With `filtered` false every tile has its own zone, so no face
// is internal: the control that shows the seams do catch.
void add_floor(BodyStore& store, bool filtered) {
    for (int x = 0; x < 5; ++x) {
        for (int z = 0; z < 5; ++z) {
            const int number = (x * 5) + z;
            static_cast<void>(
                add(store, body("tile" + std::to_string(number), BodyKind::Fixed, Shape::cuboid({1.0F, 0.5F, 1.0F}),
                                {static_cast<float>(x - 2) * 2.0F, -0.5F, static_cast<float>(z - 2) * 2.0F}, {},
                                filtered ? 0U : static_cast<std::uint32_t>(number + 1))));
        }
    }
}

struct Slide {
    float worst_speed_loss = 0.0F;  // m/s lost along the floor
    float lowest = 0.0F;
    float highest = 0.0F;
    Vec3 end{};
};

// Moves body "mover" for `ticks` at `velocity` along the floor, under gravity.
[[nodiscard]] Slide slide(BodyStore& store, Vec3 velocity, int ticks) {
    const BodyId mover = *store.find(BodyKey("mover"));
    const float start_height = store.moving(mover).position.y;
    Slide result{.lowest = start_height, .highest = start_height};
    ContactCache cache;
    Vec3 speed = velocity;
    const BroadPhaseSettings settings;
    for (int i = 0; i < ticks; ++i) {
        speed.y -= 9.81F * tick;
        EXPECT_TRUE(store.set_linear_velocity(mover, speed).has_value());
        cache.update(store, find_pairs(store, settings), settings);
        for (int pass = 0; pass < 4; ++pass) {
            for (const Contact& contact : cache.contacts()) {
                for (int p = 0; p < contact.count; ++p) {
                    const float separation = contact.points[static_cast<std::size_t>(p)].point.separation;
                    const float gap = separation + sag;
                    const float allowed = gap > 0.0F ? gap / tick : gap / tick * 0.2F;
                    const float approach = dot(speed, contact.normal);
                    if (approach > allowed) {
                        speed -= contact.normal * (approach - allowed);
                    }
                }
            }
        }
        const Vec3 along{speed.x - velocity.x, 0.0F, speed.z - velocity.z};
        result.worst_speed_loss = max_of(result.worst_speed_loss, length(along));
        const Vec3 next = store.moving(mover).position + (speed * tick);
        EXPECT_TRUE(store.set_position(mover, next).has_value());
        result.lowest = retreat::coresdk_math::min_of(result.lowest, next.y);
        result.highest = max_of(result.highest, next.y);
        result.end = next;
    }
    return result;
}

struct Mover {
    const char* name;
    Shape shape;
    float rest_height;
    Quat rotation;
};

[[nodiscard]] std::vector<Mover> movers() {
    return {{.name = "box", .shape = Shape::cuboid({0.4F, 0.4F, 0.4F}), .rest_height = 0.4F, .rotation = {}},
            {.name = "yawed box",
             .shape = Shape::cuboid({0.4F, 0.4F, 0.4F}),
             .rest_height = 0.4F,
             .rotation = quat_from_axis_angle({0.0F, 1.0F, 0.0F}, 0.7F)},
            {.name = "upright capsule", .shape = Shape::capsule(0.5F, 0.3F), .rest_height = 0.8F, .rotation = {}},
            {.name = "lying capsule",
             .shape = Shape::capsule(0.5F, 0.3F),
             .rest_height = 0.3F,
             .rotation = quat_from_axis_angle({1.0F, 0.0F, 0.0F}, half_pi)},
            {.name = "ball", .shape = Shape::ball(0.3F), .rest_height = 0.3F, .rotation = {}}};
}

// Across the middle of tiles, along a seam, and diagonally over the corners of four tiles, both ways.
struct Path {
    Vec3 start;
    Vec3 velocity;
};

[[nodiscard]] std::vector<Path> floor_paths() {
    return {{.start = {-3.5F, 0.0F, 0.1F}, .velocity = {4.0F, 0.0F, 0.0F}},
            {.start = {3.5F, 0.0F, 0.1F}, .velocity = {-4.0F, 0.0F, 0.0F}},
            {.start = {-3.5F, 0.0F, 1.0F}, .velocity = {4.0F, 0.0F, 0.0F}},
            {.start = {1.0F, 0.0F, 3.5F}, .velocity = {0.0F, 0.0F, -4.0F}},
            {.start = {-3.0F, 0.0F, -3.0F}, .velocity = {3.0F, 0.0F, 3.0F}},
            {.start = {3.0F, 0.0F, -3.0F}, .velocity = {-3.0F, 0.0F, 3.0F}}};
}

[[nodiscard]] Slide run(const Mover& mover, const Path& path, bool filtered) {
    BodyStore store;
    add_floor(store, filtered);
    const Vec3 start{path.start.x, mover.rest_height - sag, path.start.z};
    static_cast<void>(add(store, body("mover", BodyKind::Dynamic, mover.shape, start, mover.rotation)));
    return slide(store, path.velocity, 96);
}

TEST(Seam, NothingCatchesOnATiledFloor) {
    for (const Mover& mover : movers()) {
        const std::vector<Path> paths = floor_paths();
        for (std::size_t i = 0; i < paths.size(); ++i) {
            SCOPED_TRACE(::testing::Message() << mover.name << ", path " << i);
            const Slide result = run(mover, paths[i], true);
            EXPECT_LT(result.worst_speed_loss, 0.001F);
            EXPECT_GT(result.lowest, mover.rest_height - 0.01F);
            EXPECT_LT(result.highest, mover.rest_height + 0.005F);
        }
    }
}

TEST(Seam, TheSameSlidesCatchWithoutTheFilter) {
    for (const Mover& mover : movers()) {
        SCOPED_TRACE(mover.name);
        EXPECT_GT(run(mover, floor_paths()[0], false).worst_speed_loss, 0.1F);
    }
}

TEST(Seam, AWallBesideTheFloorAndAStepStillStopAMover) {
    for (const float height : {0.3F, 2.0F}) {
        for (const Mover& mover : movers()) {
            SCOPED_TRACE(::testing::Message() << mover.name << ", obstacle height " << height);
            BodyStore store;
            add_floor(store, true);
            static_cast<void>(add(store, body("wall", BodyKind::Fixed, Shape::cuboid({0.25F, height * 0.5F, 3.0F}),
                                              {2.25F, height * 0.5F, 0.0F})));
            static_cast<void>(add(store, body("mover", BodyKind::Dynamic, mover.shape,
                                              {0.0F, mover.rest_height - sag, 0.1F}, mover.rotation)));
            const Slide result = slide(store, {4.0F, 0.0F, 0.0F}, 96);
            if (height > mover.rest_height) {
                EXPECT_LT(result.end.x, 2.0F);
            } else {
                EXPECT_GT(result.worst_speed_loss, 0.1F) << "a step is still felt";
            }
        }
    }
}

[[nodiscard]] FaceMask mask_of(const BodyStore& store, const char* name) {
    return store.static_body(*store.find(BodyKey(name))).internal_faces;
}

constexpr FaceMask plus_x = face_bit(0, false);
constexpr FaceMask minus_x = face_bit(0, true);

TEST(InternalFaces, CoveredSidesOnly) {
    BodyStore store;
    const Shape tile = Shape::cuboid({1.0F, 0.5F, 1.0F});
    static_cast<void>(add(store, body("a", BodyKind::Fixed, tile, {0.0F, 0.0F, 0.0F})));
    static_cast<void>(add(store, body("b", BodyKind::Fixed, tile, {2.0F, 0.0F, 0.0F})));
    EXPECT_EQ(mask_of(store, "a"), plus_x);
    EXPECT_EQ(mask_of(store, "b"), minus_x);
}

TEST(InternalFaces, PartialCoverIsExternalAndTwoSmallBoxesCoverOneBigSide) {
    BodyStore store;
    static_cast<void>(add(store, body("big", BodyKind::Fixed, Shape::cuboid({1.0F, 0.5F, 2.0F}), {0.0F, 0.0F, 0.0F})));
    static_cast<void>(add(store, body("one", BodyKind::Fixed, Shape::cuboid({1.0F, 0.5F, 1.0F}), {2.0F, 0.0F, -1.0F})));
    EXPECT_EQ(mask_of(store, "big"), 0);
    EXPECT_EQ(mask_of(store, "one"), minus_x);
    static_cast<void>(add(store, body("two", BodyKind::Fixed, Shape::cuboid({1.0F, 0.5F, 1.0F}), {2.0F, 0.0F, 1.0F})));
    EXPECT_EQ(mask_of(store, "big"), plus_x);
}

TEST(InternalFaces, SmallGapsCountLargeGapsAndOtherZonesDoNot) {
    const Shape tile = Shape::cuboid({1.0F, 0.5F, 1.0F});
    BodyStore store;
    static_cast<void>(add(store, body("a", BodyKind::Fixed, tile, {0.0F, 0.0F, 0.0F})));
    static_cast<void>(add(store, body("close", BodyKind::Fixed, tile, {2.004F, 0.003F, 0.0F})));
    static_cast<void>(add(store, body("far", BodyKind::Fixed, tile, {-2.02F, 0.0F, 0.0F})));
    static_cast<void>(add(store, body("other zone", BodyKind::Fixed, tile, {0.0F, 0.0F, 2.0F}, {}, 7)));
    EXPECT_EQ(mask_of(store, "a"), plus_x);
    EXPECT_EQ(mask_of(store, "far"), 0);
    EXPECT_EQ(mask_of(store, "other zone"), 0);
}

TEST(InternalFaces, TurnedTilesUseTheirOwnFrame) {
    const Quat yaw = quat_from_axis_angle({0.0F, 1.0F, 0.0F}, 0.5F);
    const Quat quarter_more = quat_from_axis_angle({0.0F, 1.0F, 0.0F}, 0.5F + half_pi);
    const Shape tile = Shape::cuboid({1.0F, 0.5F, 1.0F});
    BodyStore store;
    static_cast<void>(add(store, body("a", BodyKind::Fixed, tile, {0.0F, 0.0F, 0.0F}, yaw)));
    static_cast<void>(add(store, body("b", BodyKind::Fixed, tile, rotate(yaw, {2.0F, 0.0F, 0.0F}), quarter_more)));
    static_cast<void>(add(store, body("askew", BodyKind::Fixed, tile, rotate(yaw, {-2.0F, 0.0F, 0.0F}))));
    EXPECT_EQ(mask_of(store, "a"), plus_x);
    EXPECT_NE(mask_of(store, "b"), 0);
}

TEST(InternalFaces, DoNotDependOnTheAddOrderAndSnapshotsKeepTheirs) {
    BodyStore forward;
    add_floor(forward, true);
    BodyStore backward;
    for (int i = 24; i >= 0; --i) {
        const std::string name = "tile" + std::to_string(i);
        const StaticBody& tile = forward.static_body(*forward.find(BodyKey(name)));
        static_cast<void>(add(backward, body(name, BodyKind::Fixed, tile.shape, tile.center, tile.rotation)));
    }
    for (int i = 0; i < 25; ++i) {
        const std::string name = "tile" + std::to_string(i);
        EXPECT_EQ(mask_of(forward, name.c_str()), mask_of(backward, name.c_str())) << name;
    }
    const BodyStore snapshot = forward;
    static_cast<void>(
        add(forward, body("new", BodyKind::Fixed, Shape::cuboid({1.0F, 0.5F, 1.0F}), {6.0F, -0.5F, 0.0F})));
    EXPECT_NE(mask_of(forward, "tile22"), mask_of(snapshot, "tile22"));
}

}  // namespace
