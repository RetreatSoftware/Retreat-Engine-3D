// The world as a value: hashes, add-order independence, snapshots, and the golden hashes that make every
// target (native, wasm, ASan) prove the same bits.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "world_scenes.hpp"

namespace {

using namespace retreat::engine_physics;
using namespace retreat::engine_physics::test;

// Adds `bodies` in an order set by `seed` (0: as given). A non-zero seed also churns the slots first.
World build(std::vector<BodyDesc> bodies, std::uint32_t seed) {
    World world;
    if (seed != 0) {
        std::uint32_t random = seed;
        for (std::size_t i = bodies.size(); i > 1; --i) {
            random = (random * 1664525U) + 1013904223U;
            std::swap(bodies[i - 1], bodies[(random >> 8) % i]);
        }
        std::vector<BodyId> dummies;
        for (int i = 0; i < 9; ++i) {
            const auto id = world.add(cube("dummy_" + std::to_string(i), {100.0F, 0.0F, 0.0F}, 1.0F));
            EXPECT_TRUE(id.has_value());
            dummies.push_back(id.value_or(BodyId{}));
        }
        for (const BodyId id : dummies) {
            EXPECT_TRUE(world.remove(id).has_value());
        }
    }
    for (const BodyDesc& body : bodies) {
        EXPECT_TRUE(world.add(body).has_value()) << body.key.text();
    }
    return world;
}

void push(World& world, const std::string& name, Vec3 velocity) {
    const auto id = world.bodies().find(BodyKey(name));
    ASSERT_TRUE(id.has_value()) << name;
    EXPECT_TRUE(world.set_linear_velocity(*id, velocity).has_value());
}

// Runs a scene with the pushes its golden hashes were recorded with.
void run(World& world, int from, int to) {
    for (int tick = from; tick < to; ++tick) {
        if (tick < 300 && world.bodies().find(BodyKey("walker")).has_value()) {
            push(world, "walker", {2.5F, 0.0F, 0.0F});
        }
        const auto result = world.step();
        ASSERT_TRUE(result.has_value()) << result.error().message;
    }
}

std::string hex(std::uint64_t value) {
    return std::format("0x{:016x}", value);
}

TEST(StateHash, IsNameAndExactPoseInNameOrder) {
    const World world =
        build({cube("b", {1.0F, 2.0F, 3.0F}, 1.0F), floor_box(), cube("a", {4.0F, 5.0F, 6.0F}, 1.0F)}, 0);
    Fnv1a64 expected;
    const auto body = [&expected](const char* name, Vec3 position) {
        expected.text(name);
        expected.vec(position);
        expected.quat({});
    };
    body("a", {4.0F, 5.0F, 6.0F});
    body("b", {1.0F, 2.0F, 3.0F});
    body("floor", {0.0F, -0.5F, 0.0F});
    EXPECT_EQ(world.state_hash(), expected.value());
}

TEST(StateHash, UsesTheFnv1aTestVectors) {
    Fnv1a64 hash;
    EXPECT_EQ(hash.value(), 0xcbf29ce484222325ULL);
    hash.byte('a');
    EXPECT_EQ(hash.value(), 0xaf63dc4c8601ec8cULL);
}

TEST(Determinism, TheOrderBodiesWereAddedInDoesNotMatter) {
    for (const auto& scene : {box_rain(24, true), capsule_scene(), boxes_scene()}) {
        World first = build(scene, 0);
        run(first, 0, 45);
        for (const std::uint32_t seed : {1U, 4096U}) {
            World other = build(scene, seed);
            run(other, 0, 45);
            EXPECT_EQ(hex(other.full_hash()), hex(first.full_hash())) << seed;
        }
    }
}

// Removes, teleports, toggles and adds while running, by name.
void disturb(World& world) {
    const auto find = [&world](const char* name) { return world.bodies().find(BodyKey(name)).value_or(BodyId{}); };
    ASSERT_TRUE(world.remove(find("rain_3")).has_value());
    ASSERT_TRUE(world.teleport(find("rain_7"), {0.0F, 5.0F, 0.0F}).has_value());
    ASSERT_TRUE(world.set_intangible(find("rain_11"), true).has_value());
    ASSERT_TRUE(world.set_intangible(find("wall_east"), true).has_value());
    ASSERT_TRUE(world.add(cube("late", {0.0F, 3.0F, 0.0F}, 0.4F)).has_value());
}

TEST(Determinism, TheAddOrderDoesNotMatterThroughRemovalsTeleportsAndFilterChanges) {
    World first = build(box_rain(24, true), 0);
    World other = build(box_rain(24, true), 77);
    for (World* world : {&first, &other}) {
        run(*world, 0, 40);
        disturb(*world);
        run(*world, 40, 140);
    }
    EXPECT_EQ(hex(other.full_hash()), hex(first.full_hash()));
}

TEST(Determinism, ACopyRestoredAndRerunGivesTheSameBits) {
    World world = build(box_rain(24, true), 0);
    run(world, 0, 40);  // mid-collision
    const World snapshot = world;
    const std::uint64_t at_snapshot = world.full_hash();
    run(world, 40, 120);
    const std::uint64_t first = world.full_hash();
    ASSERT_TRUE(world.remove(world.bodies().find(BodyKey("rain_0")).value_or(BodyId{})).has_value());
    ASSERT_TRUE(world.add(cube("late", {0.0F, 3.0F, 0.0F}, 0.4F)).has_value());
    ASSERT_TRUE(world.add(fixed_box("late_wall", {2.0F, 1.0F, 0.0F}, {0.1F, 1.0F, 1.0F})).has_value());
    ASSERT_TRUE(world.set_intangible(world.bodies().find(BodyKey("floor")).value_or(BodyId{}), true).has_value());
    run(world, 0, 10);
    world = snapshot;
    EXPECT_EQ(world.full_hash(), at_snapshot);
    run(world, 40, 120);
    EXPECT_EQ(world.full_hash(), first);
}

// (The rain scene is 24 boxes for 300 ticks, re-recorded 2026-12-17 for the 0.1 s test limit; the capsule and box
// scenes are unchanged.) The same numbers on native-debug, native-release, native-asan, web-dev and web-release: a
// difference between targets (or an unintended change of behaviour) changes them. Re-record only for an intended
// change.
TEST(Determinism, GoldenHashesAreTheSameOnEveryTarget) {
    World rain = build(box_rain(24, true), 0);
    World capsules = build(capsule_scene(), 0);
    World boxes = build(boxes_scene(), 0);
    run(rain, 0, 300);
    run(capsules, 0, 400);
    run(boxes, 0, 281);
    EXPECT_EQ(hex(rain.state_hash()), "0x1e4ff1fc6b57d506");
    EXPECT_EQ(hex(rain.full_hash()), "0xfa5c380ecacb1163");
    EXPECT_EQ(hex(capsules.full_hash()), "0xd663958478bc5ef3");
    EXPECT_EQ(hex(boxes.state_hash()), "0x2d1b3367ef67930f");
}

}  // namespace
