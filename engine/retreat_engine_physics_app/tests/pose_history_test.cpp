// PoseHistory: interpolation, held-back entities, and the near-only rewind against the full one (ports of the tests
// of lag_compensation.rs; the seeded property test stands for near_rewind_tests.rs).
#include "retreat_engine_physics_app/pose_history.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace retreat::engine_physics_app {
namespace {

using coresdk_math::Vec3;

PastBodies body_at(float x) {
    return {{"a", {.description = engine_api::PhysicsBody::dynamic_cube(1.0F), .translation = {x, 0.0F, 0.0F}}}};
}

float x_at(const PoseHistory& history, double view) {
    return history.at(view).at("a").translation.x;
}

TEST(PoseHistory, PosesAreInterpolatedAndClampedToWhatIsKept) {
    PoseHistory history;
    EXPECT_TRUE(history.at(3.0).empty());
    for (std::uint64_t tick = 10; tick <= 30; tick += 2) {
        history.record(tick, body_at(static_cast<float>(tick)), 10);
    }
    EXPECT_EQ(x_at(history, 25.0), 25.0F);
    EXPECT_EQ(x_at(history, 25.5), 25.5F);
    EXPECT_EQ(x_at(history, 99.0), 30.0F);
    EXPECT_EQ(x_at(history, 1.0), 20.0F) << "older ticks are gone";
}

TEST(PoseHistory, AHeldBackBodyIsDrawnBetweenItsRecords) {
    PoseHistory history;
    history.record(10, body_at(10.0F), 64);
    // Ticks 12 and 14 carry an old value of a held-back body: not recorded.
    history.record(12, body_at(10.0F), 64, {"a"});
    history.record(14, body_at(10.0F), 64, {"a"});
    history.record(16, body_at(16.0F), 64);
    EXPECT_EQ(x_at(history, 13.0), 13.0F);
    EXPECT_EQ(x_at(history, 12.0), 12.0F);
    // Held at the newest tick: it stays at its last record.
    history.record(18, body_at(16.0F), 64, {"a"});
    EXPECT_EQ(x_at(history, 18.0), 16.0F);
    // Simply gone at a tick (not held) is gone there.
    history.record(20, {}, 64);
    EXPECT_FALSE(history.at(20.0).contains("a"));
}

TEST(PoseHistory, TheNearRewindSkipsFarEntitiesButNeverAJumpInsideTheWindow) {
    PoseHistory history;
    for (std::uint64_t tick = 10; tick <= 20; ++tick) {
        // Walks 0.5 m a tick, then jumps 100 m at tick 16.
        const float walked = static_cast<float>(tick) * 0.5F;
        history.record(tick, body_at(tick < 16 ? walked : 100.0F + walked), 64);
    }
    const auto nothing = [](Vec3, float) { return false; };
    const auto before = history.near(12.5, nothing);
    ASSERT_EQ(before.size(), 1U);
    EXPECT_EQ(before[0].second.translation.x, 6.25F);
    EXPECT_TRUE(history.near(17.0, nothing).empty());
}

// A small deterministic generator (no <random> distributions).
struct Dice {
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    float next(float low, float high) {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        return low + ((high - low) * (static_cast<float>(state % 100'000U) / 100'000.0F));
    }
};

// Every entity the full rewind places within a sphere is also in the near-only answer, with the same pose.
TEST(PoseHistory, TheNearRewindKeepsEverythingThatMayBeReached) {
    Dice dice;
    for (int world = 0; world < 12; ++world) {  // the full property test uses 40 worlds (CLAUDE.md)
        PoseHistory history;
        std::vector<Vec3> positions(30);
        for (Vec3& position : positions) {
            position = {dice.next(-40.0F, 40.0F), 0.0F, dice.next(-40.0F, 40.0F)};
        }
        for (std::uint64_t tick = 1; tick <= 90; ++tick) {
            PastBodies bodies;
            HeldNames held;
            for (std::size_t index = 0; index < positions.size(); ++index) {
                Vec3& at = positions[index];
                const bool jump = dice.next(0.0F, 1.0F) < 0.01F;
                const float reach = jump ? 30.0F : 0.9F;
                at = {at.x + dice.next(-reach, reach), 0.0F, at.z + dice.next(-reach, reach)};
                const std::string name = "e" + std::to_string(index);
                if (dice.next(0.0F, 1.0F) < 0.05F) {
                    held.insert(name);
                } else if (dice.next(0.0F, 1.0F) < 0.97F) {
                    bodies.emplace(
                        name, PastBody{.description = engine_api::PhysicsBody::dynamic_cube(1.0F), .translation = at});
                }
            }
            history.record(tick, std::move(bodies), 64, std::move(held));
        }
        for (int cast = 0; cast < 40; ++cast) {
            const double view = dice.next(20.0F, 92.0F);
            const Vec3 center{dice.next(-50.0F, 50.0F), 0.0F, dice.next(-50.0F, 50.0F)};
            const float radius = dice.next(0.5F, 10.0F);
            const auto touches = [&](Vec3 point, float reach) {
                return coresdk_math::length(point - center) <= radius + reach;
            };
            PastBodies near;
            for (auto& [name, body] : history.near(view, touches)) {
                near.emplace(name, body);
            }
            for (const auto& [name, body] : history.at(view)) {
                if (!touches(body.translation, 0.87F)) {
                    continue;
                }
                ASSERT_TRUE(near.contains(name)) << name << " in world " << world << " at view " << view;
                EXPECT_EQ(near.at(name).translation.x, body.translation.x);
                EXPECT_EQ(near.at(name).translation.z, body.translation.z);
            }
        }
    }
}

TEST(PoseHistory, RotationsAreInterpolatedAlongTheShorterArc) {
    const coresdk_math::Quat from{};
    const coresdk_math::Quat to{0.0F, -1.0F, 0.0F, 0.0F};  // half a turn about Y
    const coresdk_math::Quat half = slerp_rotation(from, to, 0.5F);
    EXPECT_NEAR(half.y * half.y, 0.5F, 1.0e-5F);
    EXPECT_NEAR(half.w * half.w, 0.5F, 1.0e-5F);
    // The same rotation written with the other sign is no turn at all.
    const coresdk_math::Quat same = slerp_rotation(from, {0.0F, 0.0F, 0.0F, -1.0F}, 0.5F);
    EXPECT_EQ(same.w, 1.0F);
}

}  // namespace
}  // namespace retreat::engine_physics_app
