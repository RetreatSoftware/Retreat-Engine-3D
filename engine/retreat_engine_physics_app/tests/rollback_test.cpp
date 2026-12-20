// Snapshot, restore and replay (Rust `physics_rollback.rs`), retirement included.
#include "retreat_engine_api/rollback.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "harness.hpp"
#include "retreat_engine_api/intangible.hpp"
#include "retreat_engine_api/retired.hpp"
#include "retreat_engine_api/simulation_rng.hpp"
#include "retreat_engine_physics_app/snapshot.hpp"

namespace retreat::engine_physics_app::test {
namespace {

void drop_boxes(Harness& h, int count) {
    for (int i = 0; i < count; ++i) {
        const auto column = static_cast<float>(i % 8);
        const int row_index = (i / 8) % 8;
        const int layer_index = i / 64;
        const auto row = static_cast<float>(row_index);
        const auto layer = static_cast<float>(layer_index);
        h.ok("physics.spawn_box box_" + std::to_string(100 + i) + " " + std::to_string(column * 1.1F - 4.0F) + " " +
             std::to_string(2.0F + (layer * 1.3F)) + " " + std::to_string(row * 1.1F - 4.0F) + " 0.8");
    }
}

void exact_after_restore(int boxes, int warmup, int window) {
    Harness h;
    h.ground();
    drop_boxes(h, boxes);
    h.ticks(warmup);
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    const std::uint64_t at_capture = h.hash();
    h.ticks(window);
    const std::uint64_t first = h.hash();
    const std::uint64_t first_full = h.world().resource<PhysicsScene>().world.full_hash();
    ASSERT_NE(at_capture, first) << "the bodies must still be moving, or the test proves nothing";
    for (int attempt = 0; attempt < 2; ++attempt) {
        ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
        EXPECT_EQ(h.hash(), at_capture);
        h.ticks(window);
        EXPECT_EQ(h.hash(), first);
        EXPECT_EQ(h.world().resource<PhysicsScene>().world.full_hash(), first_full);
    }
}

TEST(Rollback, AFewBoxesResimulateToTheSameBits) {
    exact_after_restore(8, 10, 40);
}

TEST(Rollback, ManyBoxesMidCollisionResimulateToTheSameBits) {
    exact_after_restore(24, 40, 30);
}

TEST(Rollback, ALongWindowStillMatches) {
    exact_after_restore(6, 5, 128);
}

TEST(Rollback, BodiesSpawnedInTheWindowAreRemovedAndTheReplaySpawnsThemAgain) {
    Harness h;
    h.ground();
    drop_boxes(h, 8);
    h.ticks(10);
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    const std::uint64_t at_capture = h.hash();
    const auto play = [&h] {
        h.ticks(5);
        h.ok("physics.spawn_box late_box 0 4 0 0.8");
        h.ticks(20);
        return h.hash();
    };
    const std::uint64_t first = play();
    ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
    EXPECT_EQ(h.hash(), at_capture);
    EXPECT_FALSE(h.world().find_by_name("late_box").has_value());
    EXPECT_EQ(play(), first);
}

TEST(Rollback, ADespawnedBodyRefusesTheRestoreAndNothingChanges) {
    Harness h;
    h.ground();
    drop_boxes(h, 8);
    h.ticks(10);
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    h.ticks(5);
    h.world().despawn(h.named("box_103"));
    h.ticks(2);
    const std::uint64_t before = h.hash();
    const auto restored = restore_physics(h.world(), snapshot);
    ASSERT_FALSE(restored.has_value());
    EXPECT_EQ(restored.error().despawned, std::vector<std::string>{"box_103"});
    EXPECT_NE(restored.error().message.find("delay despawning bodies"), std::string::npos);
    EXPECT_EQ(h.hash(), before);
}

TEST(Rollback, TheRngAndTheClockAreRewound) {
    Harness h;
    h.ground();
    h.ticks(7);
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    const std::uint64_t first = h.world().resource<engine_api::SimulationRng>().rng.next_u64();
    const std::uint64_t tick = h.world().resource<engine_api::FixedTime>().tick();
    h.ticks(30);
    ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
    EXPECT_EQ(h.world().resource<engine_api::SimulationRng>().rng.next_u64(), first);
    EXPECT_EQ(h.world().resource<engine_api::FixedTime>().tick(), tick);
}

TEST(Rollback, ARetiredBodyComesBackAndTheReplayRetiresItAgain) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_wall pillar 6 1 0 1 2 1");
    drop_boxes(h, 8);
    h.ticks(10);
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    const auto box = h.named("box_103");
    const auto pillar = h.named("pillar");
    const auto replay = [&h] {
        h.ticks(3);
        h.ok("physics.remove box_103");
        h.ok("physics.remove pillar");
        h.ticks(12);
        return h.hash();
    };
    const std::uint64_t first = replay();
    EXPECT_TRUE(h.world().has<engine_api::RetiredEntity>(box));
    EXPECT_EQ(compute_state_hash(h.world()).bodies, 8U);
    h.ok("assert.ray_miss 6 5 0 0 -1 0 4.5");
    ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
    EXPECT_FALSE(h.world().has<engine_api::RetiredEntity>(box));
    EXPECT_FALSE(h.world().has<engine_api::RetiredEntity>(pillar));
    h.ok("assert.ray_hit pillar 3 6 5 0 0 -1 0 10");
    EXPECT_EQ(replay(), first);
}

TEST(Rollback, ARetiredBodyIsDespawnedAfterTheRollbackWindowAndItsNameIsFree) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_wall pillar 6 1 0 1 2 1");
    drop_boxes(h, 2);
    h.ticks(3);
    const auto box = h.named("box_101");
    h.ok("physics.remove box_101");
    h.ok("physics.remove pillar");
    h.ticks(5);
    EXPECT_TRUE(h.world().is_alive(box));
    h.ticks(static_cast<int>(engine_api::rollback_window_ticks));
    EXPECT_FALSE(h.world().is_alive(box));
    h.ok("physics.spawn_wall pillar 6 1 0 1 2 1");
    h.ticks(1);
    h.ok("assert.ray_hit pillar 3 6 5 0 0 -1 0 10");
}

TEST(Rollback, ARewindIntoTheWindowStillWorksAfterARetiredPieceWasPurged) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_wall pillar 6 1 0 1 2 1");
    drop_boxes(h, 2);
    h.ticks(3);
    h.ok("physics.remove pillar");
    h.ticks(10);
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    const std::uint64_t at_capture = h.hash();
    h.ticks(static_cast<int>(engine_api::rollback_window_ticks) - 2);
    ASSERT_FALSE(h.world().find_by_name("pillar").has_value());
    ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
    EXPECT_EQ(h.hash(), at_capture);
    h.ok("physics.spawn_wall pillar 6 1 0 1 2 1");
    h.ticks(1);
    h.ok("assert.ray_hit pillar 3 6 5 0 0 -1 0 10");
}

TEST(Rollback, ABodyWhoseDescriptionWasRemovedRefusesTheRestore) {
    Harness h;
    h.ground();
    drop_boxes(h, 2);
    h.ticks(3);
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    h.world().remove<engine_api::PhysicsBody>(h.named("box_101"));
    h.ticks(2);
    const auto restored = restore_physics(h.world(), snapshot);
    ASSERT_FALSE(restored.has_value());
    EXPECT_EQ(restored.error().despawned, std::vector<std::string>{"box_101"});
}

TEST(Rollback, ABodyNotYetCreatedAtTheCaptureIsMadeFromThePoseItHadThen) {
    Harness h;
    h.ground();
    h.ticks(1);
    const auto ball = h.world().spawn_named("ball");
    ASSERT_TRUE(ball.has_value());
    h.world().add<engine_api::PhysicsBody>(*ball, engine_api::PhysicsBody::dynamic_cube(1.0F));
    h.world().add<engine_api::Transform>(*ball, engine_api::Transform{.translation = {0.0F, 3.0F, 0.0F}});
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    h.ticks(20);
    const std::uint64_t first = h.hash();
    ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
    EXPECT_FALSE(h.world().has<engine_api::PhysicsVelocity>(*ball));
    h.ticks(20);
    EXPECT_EQ(h.hash(), first);
}

TEST(Rollback, IntangibilityAndSteppingStateAreRewound) {
    Harness h;
    h.ground();
    h.ok("physics.spawn_character hero 0 0.91 0 0.5 0.4");
    h.ok("physics.set_stepping hero 0.35 45");
    h.ticks(10);
    h.ok("assert.grounded hero true");
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    h.ok("physics.set_intangible hero 1");
    h.ok("physics.teleport hero 0 9 0");
    h.ticks(2);
    h.ok("assert.grounded hero false");
    ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
    h.ok("assert.grounded hero true");
    EXPECT_FALSE(h.world().has<engine_api::Intangible>(h.named("hero")));
    EXPECT_NEAR(h.position("hero").y, 0.91F, 0.05F);
}

// A snapshot holds only the registered components some entity had; a restore still removes the others.
struct Marker {
    int value = 0;
};

TEST(Rollback, AComponentNoEntityHeldAtTheCaptureIsRemovedByTheRestore) {
    Harness h;
    engine_api::register_rollback_component<Marker>(h.world(), "test.marker");
    const PhysicsSnapshot snapshot = capture_physics(h.world());
    const engine_api::Entity thing = *h.world().spawn_named("thing");
    h.world().add<Marker>(thing, Marker{.value = 3});
    h.ticks(1);
    ASSERT_TRUE(restore_physics(h.world(), snapshot).has_value());
    // The entity was made after the capture; whatever happens to it, no Marker survives.
    EXPECT_TRUE(h.world().holders_of<Marker>().empty());
}

}  // namespace
}  // namespace retreat::engine_physics_app::test
