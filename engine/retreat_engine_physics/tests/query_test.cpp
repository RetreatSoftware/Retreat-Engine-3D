// Ray, shape and arc casts. Ports of the Rust tests `casts_report_the_closest_live_body_and_skip_excluded_and_
// removed_ones`, `casts_find_fixed_bodies_through_the_index_as_they_change`,
// `a_swing_touches_what_its_arc_reaches_and_a_wall_stops_it` and `an_arc_spreads_its_balls_evenly_about_the_axis`.
#include "retreat_engine_physics/query.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_physics/fnv1a.hpp"
#include "retreat_engine_physics/world.hpp"
#include "world_scenes.hpp"

namespace retreat::engine_physics::test {
namespace {

using coresdk_math::quat_from_axis_angle;

constexpr float quarter_turn = 0.785398163F;  // 45 degrees

[[nodiscard]] BodyId add(World& world, const BodyDesc& body) {
    const auto id = world.add(body);
    EXPECT_TRUE(id.has_value()) << body.key.text();
    return id.value_or(BodyId{});
}

[[nodiscard]] std::optional<CastHit> ray(const World& world, Vec3 origin, Vec3 direction, float max,
                                         const QueryFilter& filter = {}) {
    return cast_ray(world.bodies(), {.origin = origin, .direction = direction, .max_distance = max}, filter);
}

[[nodiscard]] std::optional<CastHit> sweep(const World& world, const Shape& shape, Vec3 origin, Vec3 direction,
                                           float max, Quat rotation = {}) {
    return cast_shape(
        world.bodies(),
        {.shape = shape, .origin = origin, .rotation = rotation, .direction = direction, .max_distance = max});
}

// Checks the name and distance and returns the hit (an empty one after a failure).
CastHit expect_hit(const std::optional<CastHit>& hit, const std::string& name, float distance,
                   float tolerance = 1e-3F) {
    const CastHit found = hit.value_or(CastHit{});
    EXPECT_TRUE(hit.has_value()) << "nothing hit, expected " << name;
    EXPECT_EQ(found.key.text(), name);
    EXPECT_NEAR(found.distance, distance, tolerance) << name;
    return found;
}

void expect_vec(Vec3 actual, Vec3 expected, float tolerance = 1e-3F) {
    EXPECT_NEAR(actual.x, expected.x, tolerance);
    EXPECT_NEAR(actual.y, expected.y, tolerance);
    EXPECT_NEAR(actual.z, expected.z, tolerance);
}

// One target of each shape, far apart on z, each with its surface at x = 2 as seen from -x.
[[nodiscard]] World targets() {
    World world;
    (void)add(world, fixed_box("box", {3.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}));
    (void)add(world, desc("ball", BodyKind::Fixed, Shape::ball(1.0F), {3.0F, 0.0F, 10.0F}));
    (void)add(world, desc("capsule", BodyKind::Fixed, Shape::capsule(1.0F, 1.0F), {3.0F, 0.0F, 20.0F}));
    return world;
}

constexpr std::array<std::pair<const char*, float>, 3> target_rows{
    {{"box", 0.0F}, {"ball", 10.0F}, {"capsule", 20.0F}}};

TEST(RayCastTest, HitsEveryShapeAtItsSurface) {
    const World world = targets();
    for (const auto& [name, z] : target_rows) {
        const CastHit hit = expect_hit(ray(world, {0.0F, 0.0F, z}, {5.0F, 0.0F, 0.0F}, 10.0F), name, 2.0F);
        expect_vec(hit.point, {2.0F, 0.0F, z});
        expect_vec(hit.normal, {-1.0F, 0.0F, 0.0F});
    }
}

TEST(RayCastTest, MissesBesideBehindAndBeyondTheRange) {
    const World world = targets();
    for (const auto& [name, z] : target_rows) {
        EXPECT_FALSE(ray(world, {0.0F, 2.5F, z}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value()) << name;
        EXPECT_FALSE(ray(world, {0.0F, 0.0F, z}, {-1.0F, 0.0F, 0.0F}, 10.0F).has_value()) << name;
        EXPECT_FALSE(ray(world, {0.0F, 0.0F, z}, {1.0F, 0.0F, 0.0F}, 1.99F).has_value()) << name;
        EXPECT_TRUE(ray(world, {0.0F, 0.0F, z}, {1.0F, 0.0F, 0.0F}, 2.0F).has_value()) << name << " inclusive";
    }
}

TEST(RayCastTest, StartingInsideHitsAtZeroWithNoNormal) {
    const World world = targets();
    for (const auto& [name, z] : target_rows) {
        const CastHit hit = expect_hit(ray(world, {3.0F, 0.0F, z}, {1.0F, 0.0F, 0.0F}, 0.0F), name, 0.0F);
        expect_vec(hit.normal, {});
    }
}

TEST(RayCastTest, GrazingAndRotatedTargets) {
    World world;
    (void)add(world, desc("ball", BodyKind::Fixed, Shape::ball(1.0F), {3.0F, 0.0F, 0.0F}));
    (void)add(world, fixed_box("turned", {3.0F, 0.0F, 10.0F}, {1.0F, 1.0F, 1.0F},
                               quat_from_axis_angle({0.0F, 1.0F, 0.0F}, quarter_turn)));
    EXPECT_TRUE(ray(world, {0.0F, 0.999F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value());
    EXPECT_FALSE(ray(world, {0.0F, 1.001F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value());
    // The turned box shows a corner: its edge is sqrt(2) from the center.
    expect_hit(ray(world, {0.0F, 0.0F, 10.0F}, {1.0F, 0.0F, 0.0F}, 10.0F), "turned",
               3.0F - std::numbers::sqrt2_v<float>);
}

TEST(RayCastTest, AnInvalidCastHitsNothing) {
    const World world = targets();
    EXPECT_FALSE(ray(world, {}, {}, 10.0F).has_value());
    EXPECT_FALSE(ray(world, {}, {1.0F, 0.0F, 0.0F}, -1.0F).has_value());
    EXPECT_FALSE(ray(world, {std::nanf(""), 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value());
    EXPECT_FALSE(sweep(world, Shape::ball(0.5F), {}, {1.0F, 0.0F, 0.0F}, 10.0F, {0.0F, 0.0F, 0.0F, 2.0F}));
}

// Every cast shape against every target shape, head on.
TEST(ShapeCastTest, EveryPairOfShapesHitsAtTheExactDistance) {
    const World world = targets();
    const std::array<std::pair<const char*, Shape>, 3> movers{{{"ball", Shape::ball(0.5F)},
                                                               {"box", Shape::cuboid({0.5F, 0.5F, 0.5F})},
                                                               {"capsule", Shape::capsule(0.5F, 0.5F)}}};
    for (const auto& [mover, shape] : movers) {
        for (const auto& [name, z] : target_rows) {
            SCOPED_TRACE(std::string(mover) + " into " + name);
            const CastHit hit =
                expect_hit(sweep(world, shape, {0.0F, 0.0F, z}, {1.0F, 0.0F, 0.0F}, 10.0F), name, 1.5F, 2e-3F);
            expect_vec(hit.normal, {-1.0F, 0.0F, 0.0F}, 2e-2F);
            EXPECT_NEAR(hit.point.x, 2.0F, 0.02F);
            EXPECT_NEAR(hit.point.z, z, 0.02F);
            EXPECT_FALSE(sweep(world, shape, {0.0F, 0.0F, z}, {-1.0F, 0.0F, 0.0F}, 10.0F).has_value());
            EXPECT_FALSE(sweep(world, shape, {0.0F, 0.0F, z}, {1.0F, 0.0F, 0.0F}, 1.4F).has_value());
            EXPECT_FALSE(sweep(world, shape, {0.0F, 3.1F, z}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value());
            const auto inside = sweep(world, shape, {3.0F, 0.0F, z}, {1.0F, 0.0F, 0.0F}, 10.0F);
            expect_hit(inside, name, 0.0F);
        }
    }
}

TEST(ShapeCastTest, ALineTouchReportsTheMiddleOfThePatch) {
    World world;
    (void)add(world, fixed_box("wall", {3.0F, 1.0F, 0.0F}, {1.0F, 4.0F, 4.0F}));
    const CastHit hit = expect_hit(
        sweep(world, Shape::capsule(0.5F, 0.5F), {0.0F, 1.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F), "wall", 1.5F);
    expect_vec(hit.point, {2.0F, 1.0F, 0.0F}, 0.02F);
}

TEST(ShapeCastTest, ABallMeetsAnEdgeWithTheTrueDirection) {
    World world;
    (void)add(world, fixed_box("box", {3.0F, -1.0F, 0.0F}, {1.0F, 1.0F, 1.0F}));
    // The center passes 0.3 above the top face: the ball of radius 0.5 meets the edge at x = 2, y = 0.
    const CastHit hit =
        expect_hit(sweep(world, Shape::ball(0.5F), {0.0F, 0.3F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F), "box", 2.0F - 0.4F);
    expect_vec(hit.point, {2.0F, 0.0F, 0.0F}, 2e-3F);
    expect_vec(hit.normal, {-0.8F, 0.6F, 0.0F}, 2e-3F);
}

TEST(ShapeCastTest, RotatedBoxesMeetCornerFirst) {
    World world;
    (void)add(world, fixed_box("box", {5.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}));
    const Quat turned = quat_from_axis_angle({0.0F, 0.0F, 1.0F}, quarter_turn);
    const CastHit hit = expect_hit(
        sweep(world, Shape::cuboid({1.0F, 1.0F, 1.0F}), {0.0F, 0.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, 10.0F, turned), "box",
        4.0F - std::numbers::sqrt2_v<float>);
    expect_vec(hit.normal, {-1.0F, 0.0F, 0.0F});
}

TEST(ShapeCastTest, ACapsuleDoesNotSnagOnAWallItPassesBeside) {
    World world;
    (void)add(world, fixed_box("wall", {3.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}));
    EXPECT_FALSE(sweep(world, Shape::capsule(0.5F, 0.5F), {0.0F, 0.0F, 1.52F}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value());
    EXPECT_TRUE(sweep(world, Shape::capsule(0.5F, 0.5F), {0.0F, 0.0F, 1.48F}, {1.0F, 0.0F, 0.0F}, 10.0F).has_value());
}

// A cast that starts against a surface: the Rust build's parry reports it only when the cast moves into it. A second
// cast from where a first one stopped (the third-person camera behind a wall) must be free to leave.
TEST(ShapeCastTest, AStartingTouchHitsOnlyWhenTheCastCloses) {
    const World world = targets();
    const std::array<std::pair<const char*, Shape>, 3> movers{{{"ball", Shape::ball(0.5F)},
                                                               {"box", Shape::cuboid({0.5F, 0.5F, 0.5F})},
                                                               {"capsule", Shape::capsule(0.5F, 0.5F)}}};
    for (const auto& [mover, shape] : movers) {
        for (const auto& [name, z] : target_rows) {
            SCOPED_TRACE(std::string(mover) + " against " + name);
            const Vec3 touching{1.5F, 0.0F, z};  // every target's surface is at x = 2
            EXPECT_FALSE(sweep(world, shape, touching, {-1.0F, 0.0F, 0.0F}, 5.0F).has_value()) << "away";
            EXPECT_FALSE(sweep(world, shape, touching, {0.0F, 0.0F, 1.0F}, 5.0F).has_value()) << "along";
            expect_hit(sweep(world, shape, touching, {1.0F, 0.0F, 0.0F}, 5.0F), name, 0.0F);
            expect_hit(sweep(world, shape, {1.501F, 0.0F, z}, {-1.0F, 0.0F, 0.0F}, 5.0F), name, 0.0F);
        }
    }
}

TEST(ShapeCastTest, ASecondCastLeavesFromWhereTheFirstStopped) {
    const World world = targets();
    const std::array<Shape, 3> movers{Shape::ball(0.25F), Shape::cuboid({0.25F, 0.25F, 0.25F}),
                                      Shape::capsule(0.25F, 0.25F)};
    const Vec3 into = coresdk_math::normalize_or({1.0F, 0.1F, 0.0F}, {});
    for (const Shape& shape : movers) {
        for (const auto& [name, z] : target_rows) {
            SCOPED_TRACE(name);
            const Vec3 origin{-1.3F, 0.0F, z};
            const auto first = sweep(world, shape, origin, into, 10.0F);
            ASSERT_TRUE(first.has_value());
            const float stopped = first.value_or(CastHit{}).distance;
            EXPECT_FALSE(sweep(world, shape, origin + (into * stopped), -into, 5.0F).has_value());
        }
    }
}

TEST(CastOrderTest, TheClosestWinsAndATieGoesToTheSmallerNameWhateverTheAddOrder) {
    for (const bool reversed : {false, true}) {
        World world;
        std::vector<BodyDesc> bodies{
            fixed_box("b_static", {3.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F}),
            desc("a_moving", BodyKind::Dynamic, Shape::cuboid({1.0F, 1.0F, 1.0F}), {3.0F, 0.0F, 0.0F}),
            fixed_box("z_near", {3.0F, 0.0F, 5.0F}, {1.0F, 1.0F, 1.0F}),
            fixed_box("a_far", {4.0F, 0.0F, 5.0F}, {1.0F, 1.0F, 1.0F})};
        if (reversed) {
            std::ranges::reverse(bodies);
        }
        for (const BodyDesc& body : bodies) {
            (void)add(world, body);
        }
        expect_hit(ray(world, {}, {1.0F, 0.0F, 0.0F}, 10.0F), "a_moving", 2.0F);
        expect_hit(ray(world, {0.0F, 0.0F, 5.0F}, {1.0F, 0.0F, 0.0F}, 10.0F), "z_near", 2.0F);
    }
}

TEST(CastFilterTest, ExclusionsIntangibleAndRemovedBodiesAndFixedOnly) {
    World world;
    const BodyId near = add(world, fixed_box("near", {3.0F, 0.0F, 0.0F}, {0.1F, 2.0F, 2.0F}));
    const BodyId mover = add(world, desc("mover", BodyKind::Character, Shape::capsule(0.5F, 0.4F), {1.5F, 0.0F, 0.0F}));
    (void)add(world, fixed_box("far", {900.0F, 0.0F, -700.0F}, {0.1F, 2.0F, 2.0F}));
    const Vec3 east{1.0F, 0.0F, 0.0F};
    expect_hit(ray(world, {}, east, 2000.0F), "mover", 1.1F);
    const std::array<BodyId, 1> exclude{mover};
    expect_hit(ray(world, {}, east, 10.0F, {.exclude = exclude, .fixed_only = false}), "near", 2.9F);
    expect_hit(ray(world, {}, east, 10.0F, {.exclude = {}, .fixed_only = true}), "near", 2.9F);
    expect_hit(ray(world, {897.0F, 0.0F, -700.0F}, east, 10.0F), "far", 2.9F);

    ASSERT_TRUE(world.set_intangible(mover, true).has_value());
    expect_hit(ray(world, {}, east, 10.0F), "near", 2.9F);
    ASSERT_TRUE(world.set_intangible(near, true).has_value());
    EXPECT_FALSE(ray(world, {}, east, 10.0F).has_value());
    ASSERT_TRUE(world.set_intangible(near, false).has_value());
    ASSERT_TRUE(world.set_intangible(mover, false).has_value());
    ASSERT_TRUE(world.remove(mover).has_value());
    expect_hit(ray(world, {}, east, 10.0F), "near", 2.9F);
}

TEST(CastTest, CastingNeverChangesTheWorld) {
    World world;
    for (const BodyDesc& body : boxes_scene()) {
        (void)add(world, body);
    }
    for (int tick = 0; tick < 20; ++tick) {
        ASSERT_TRUE(world.step().has_value());
    }
    const std::uint64_t before = world.full_hash();
    (void)ray(world, {0.0F, 5.0F, 0.0F}, {0.0F, -1.0F, 0.0F}, 10.0F);
    (void)sweep(world, Shape::capsule(0.5F, 0.5F), {0.0F, 5.0F, 0.0F}, {0.0F, -1.0F, 0.0F}, 10.0F);
    (void)cast_arc(world.bodies(), {.origin = {0.0F, 1.0F, 3.0F},
                                    .forward = {0.0F, 0.0F, -1.0F},
                                    .up = {0.0F, 1.0F, 0.0F},
                                    .arc_degrees = 120.0F,
                                    .reach = 4.0F,
                                    .radius = 0.2F,
                                    .rays = 9});
    EXPECT_EQ(world.full_hash(), before);
}

TEST(ArcTest, AnArcSpreadsItsBallsEvenlyAboutTheAxis) {
    const auto directions = arc_directions({0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F}, 90.0F, 3);
    ASSERT_EQ(directions.size(), 3U);
    expect_vec(directions[1], {0.0F, 0.0F, -1.0F}, 1e-6F);
    for (const Vec3 end : {directions[0], directions[2]}) {
        EXPECT_NEAR(dot(end, {0.0F, 0.0F, -1.0F}), std::sqrt(0.5F), 1e-5F);
        EXPECT_NEAR(end.y, 0.0F, 1e-6F);
    }
    EXPECT_LT(directions[0].x * directions[2].x, 0.0F) << "one to each side";
    const auto thrust = arc_directions({0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F}, 90.0F, 1);
    ASSERT_EQ(thrust.size(), 1U);
    expect_vec(thrust[0], {0.0F, 0.0F, -1.0F}, 1e-6F);
    EXPECT_TRUE(arc_directions({}, {0.0F, 1.0F, 0.0F}, 90.0F, 3).empty());
}

TEST(ArcTest, ASwingTouchesWhatItsArcReachesAndAWallStopsIt) {
    World world;
    (void)add(world, desc("target", BodyKind::Character, Shape::capsule(0.5F, 0.4F), {-3.5F, 0.9F, 5.0F}));
    (void)add(world, desc("side", BodyKind::Character, Shape::capsule(0.5F, 0.4F), {-5.0F, 0.9F, 3.5F}));
    (void)add(world, fixed_box("screen", {4.0F, 1.5F, 5.0F}, {0.1F, 1.5F, 1.5F}));
    (void)add(world, desc("hidden", BodyKind::Character, Shape::capsule(0.5F, 0.4F), {5.0F, 0.9F, 5.0F}));
    const auto swing = [&](Vec3 origin, float degrees, float reach, std::uint32_t rays) {
        std::string names;
        for (const CastHit& hit : cast_arc(world.bodies(), {.origin = origin,
                                                            .forward = {1.0F, 0.0F, 0.0F},
                                                            .up = {0.0F, 1.0F, 0.0F},
                                                            .arc_degrees = degrees,
                                                            .reach = reach,
                                                            .radius = 0.2F,
                                                            .rays = rays})) {
            names += hit.key.text() + " ";
        }
        return names;
    };
    EXPECT_EQ(swing({-5.0F, 1.0F, 5.0F}, 0.0F, 2.0F, 1), "target ");
    EXPECT_EQ(swing({-5.0F, 1.0F, 5.0F}, 180.0F, 2.0F, 9), "side target ");
    EXPECT_EQ(swing({-5.0F, 1.0F, 5.0F}, 0.0F, 0.5F, 1), "");
    EXPECT_EQ(swing({2.0F, 1.0F, 5.0F}, 0.0F, 4.0F, 1), "screen ");
}

// Every bit of a fixed set of casts over a scene of turned shapes: the same on all five presets.
TEST(CastDeterminismTest, TheSameCastsGiveTheSameBitsOnEveryTarget) {
    World world;
    const std::array<Shape, 3> shapes{Shape::cuboid({0.4F, 0.7F, 0.3F}), Shape::ball(0.6F),
                                      Shape::capsule(0.5F, 0.35F)};
    for (int i = 0; i < 30; ++i) {
        const Vec3 position{static_cast<float>((i * 7) % 11) - 5.0F, static_cast<float>(i % 3),
                            static_cast<float>((i * 5) % 13) - 6.0F};
        const Vec3 axis = coresdk_math::normalize_or({1.0F, static_cast<float>(i % 4), 2.0F}, {});
        (void)add(world, desc("body" + std::to_string(i), BodyKind::Fixed, shapes[static_cast<std::size_t>(i % 3)],
                              position, quat_from_axis_angle(axis, static_cast<float>(i) * 0.37F)));
    }
    Fnv1a64 hash;
    const auto feed = [&hash](const std::optional<CastHit>& hit) {
        hash.word(hit.has_value() ? 1U : 0U);
        if (!hit.has_value()) {
            return;
        }
        hash.text(hit->key.text());
        for (const float value :
             {hit->distance, hit->point.x, hit->point.y, hit->point.z, hit->normal.x, hit->normal.y, hit->normal.z}) {
            hash.real(value);
        }
    };
    int hits = 0;
    for (int i = 0; i < 64; ++i) {
        const float angle = static_cast<float>(i) * 0.1F;
        const Vec3 origin{-9.0F, 1.0F, static_cast<float>(i % 9) - 4.0F};
        const Vec3 direction{1.0F, coresdk_math::sine(angle) * 0.1F, coresdk_math::cosine(angle) * 0.5F};
        const auto first = ray(world, origin, direction, 30.0F);
        hits += first.has_value() ? 1 : 0;
        feed(first);
        const Quat turn = quat_from_axis_angle({0.0F, 1.0F, 0.0F}, angle);
        for (const Shape& shape : shapes) {
            feed(sweep(world, shape, origin, direction, 30.0F, turn));
        }
    }
    EXPECT_GT(hits, 20);
    EXPECT_EQ(hash.value(), 0x157df476bdbe4d94ULL);
}

TEST(CastSeamTest, ABallOverTiledBoxesNeverGetsANormalFromASharedSide) {
    BodyStore store;
    for (int i = 0; i < 3; ++i) {
        const auto tile = store.add({.key = BodyKey("tile_" + std::to_string(i)),
                                     .kind = BodyKind::Fixed,
                                     .shape = Shape::cuboid({0.5F, 0.5F, 0.5F}),
                                     .shape_offset = {},
                                     .position = {static_cast<float>(i), -0.5F, 0.0F},
                                     .rotation = {}});
        ASSERT_TRUE(tile.has_value());
    }
    // Falling onto the seam between two tiles: the corner of one tile must not tilt the normal.
    for (const float x : {0.45F, 0.5F, 0.55F}) {
        const auto hit = cast_shape(store, {.shape = Shape::ball(0.2F),
                                            .origin = {x, 1.0F, 0.0F},
                                            .rotation = {},
                                            .direction = {0.0F, -1.0F, 0.0F},
                                            .max_distance = 5.0F});
        const CastHit found = hit.value_or(CastHit{});
        ASSERT_TRUE(hit.has_value());
        EXPECT_NEAR(found.distance, 0.8F, 1e-3F);
        EXPECT_NEAR(found.normal.y, 1.0F, 1e-5F) << x;
    }
}

}  // namespace
}  // namespace retreat::engine_physics::test
