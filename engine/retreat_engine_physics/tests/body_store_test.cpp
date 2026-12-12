#include "retreat_engine_physics/body_store.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <string>

namespace {

using namespace retreat::engine_physics;
using retreat::coresdk_math::Vec3;

BodyDesc box(const std::string& name, BodyKind kind = BodyKind::Dynamic, Vec3 position = {}) {
    return {.key = BodyKey(name),
            .kind = kind,
            .shape = Shape::cuboid({0.5F, 0.5F, 0.5F}),
            .shape_offset = {},
            .position = position,
            .rotation = {}};
}

BodyId must_add(BodyStore& store, const BodyDesc& desc) {
    const auto added = store.add(desc);
    EXPECT_TRUE(added.has_value()) << desc.key.text();
    return added.value_or(BodyId{});
}

TEST(PhysicsBodyStore, RankFollowsTheKeyBytesNotTheAddOrder) {
    BodyStore store;
    const BodyId c = must_add(store, box("c"));
    const BodyId a = must_add(store, box("a"));
    const BodyId upper = must_add(store, box("B"));          // 'B' (0x42) sorts before 'a' (0x61)
    const BodyId accent = must_add(store, box("\xC3\xA9"));  // UTF-8 bytes are above ASCII, as unsigned bytes
    EXPECT_EQ(store.rank_of(upper), 0U);
    EXPECT_EQ(store.rank_of(a), 1U);
    EXPECT_EQ(store.rank_of(c), 2U);
    EXPECT_EQ(store.rank_of(accent), 3U);
}

TEST(PhysicsBodyStore, StaticAndMovingBodiesRankInTheirOwnSpaces) {
    BodyStore store;
    const BodyId wall_b = must_add(store, box("wall_b", BodyKind::Fixed));
    const BodyId wall_a = must_add(store, box("wall_a", BodyKind::Fixed));
    const BodyId mover = must_add(store, box("mover"));
    EXPECT_EQ(store.rank_of(wall_a), 0U);
    EXPECT_EQ(store.rank_of(wall_b), 1U);
    EXPECT_EQ(store.rank_of(mover), 0U);
    EXPECT_TRUE(wall_a.is_static());
    EXPECT_EQ(store.static_count(), 2U);
}

TEST(PhysicsBodyStore, RanksStayPackedAfterRemovalAndReuseOfASlot) {
    BodyStore store;
    const BodyId a = must_add(store, box("a"));
    const BodyId b = must_add(store, box("b"));
    const BodyId c = must_add(store, box("c"));
    ASSERT_TRUE(store.remove(b).has_value());
    EXPECT_EQ(store.rank_of(a), 0U);
    EXPECT_EQ(store.rank_of(c), 1U);
    const BodyId between = must_add(store, box("bb"));  // reuses b's slot, ranks between a and c
    EXPECT_EQ(between.index(), b.index());
    EXPECT_NE(between, b);  // a later generation
    EXPECT_FALSE(store.is_live(b));
    EXPECT_EQ(store.rank_of(a), 0U);
    EXPECT_EQ(store.rank_of(between), 1U);
    EXPECT_EQ(store.rank_of(c), 2U);
    EXPECT_FALSE(store.is_live(BodyId::moving(7)));
}

TEST(PhysicsBodyStore, ErrorsNameWhatIsWrong) {
    BodyStore store;
    must_add(store, box("a"));
    must_add(store, box("wall", BodyKind::Fixed));
    EXPECT_EQ(store.add(box("")).error(), PhysicsError::EmptyKey);
    EXPECT_EQ(store.add(box("a")).error(), PhysicsError::DuplicateKey);
    EXPECT_EQ(store.add(box("wall")).error(), PhysicsError::DuplicateKey);
    EXPECT_EQ(store.add(box("wall", BodyKind::Fixed)).error(), PhysicsError::DuplicateKey);
    BodyDesc bad_shape = box("x");
    bad_shape.shape = Shape::ball(0.0F);
    EXPECT_EQ(store.add(bad_shape).error(), PhysicsError::InvalidShape);
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(store.add(box("y", BodyKind::Dynamic, {nan, 0.0F, 0.0F})).error(), PhysicsError::NonFinite);
    EXPECT_EQ(store.remove(BodyId::moving(9)).error(), PhysicsError::UnknownBody);
    EXPECT_EQ(store.remove(*store.find(BodyKey("wall"))).error(), PhysicsError::StaticBody);
    EXPECT_EQ(store.live_moving_count(), 1U);
    for (const PhysicsError error : {PhysicsError::EmptyKey, PhysicsError::DuplicateKey, PhysicsError::InvalidShape,
                                     PhysicsError::NonFinite, PhysicsError::UnknownBody, PhysicsError::StaticBody}) {
        EXPECT_GT(std::string(describe(error)).size(), 20U);
    }
}

TEST(PhysicsBodyStore, SettersRejectNonFiniteValuesAndLeaveTheBodyAlone) {
    BodyStore store;
    const BodyId id = must_add(store, box("a", BodyKind::Dynamic, {1.0F, 2.0F, 3.0F}));
    constexpr float inf = std::numeric_limits<float>::infinity();
    EXPECT_EQ(store.set_position(id, {inf, 0.0F, 0.0F}).error(), PhysicsError::NonFinite);
    EXPECT_EQ(store.moving(id).position, Vec3(1.0F, 2.0F, 3.0F));
    EXPECT_TRUE(store.set_position(id, {4.0F, 5.0F, 6.0F}).has_value());
    EXPECT_EQ(store.set_linear_velocity(id, {0.0F, inf, 0.0F}).error(), PhysicsError::NonFinite);
    EXPECT_TRUE(store.set_asleep(id, true).has_value());
    EXPECT_TRUE(store.moving(id).asleep);
}

TEST(PhysicsBodyStore, ShapeOffsetMovesTheCenter) {
    BodyStore store;
    BodyDesc desc = box("ground", BodyKind::Fixed);
    desc.shape_offset = {0.0F, -0.5F, 0.0F};
    const BodyId id = must_add(store, desc);
    EXPECT_EQ(store.static_body(id).center, Vec3(0.0F, -0.5F, 0.0F));
}

TEST(PhysicsBodyStore, ACopyIsASnapshotThatSharesStaticsUntilOneIsAdded) {
    BodyStore store;
    must_add(store, box("wall_1", BodyKind::Fixed));
    const BodyStore snapshot = store;
    must_add(store, box("wall_2", BodyKind::Fixed));
    must_add(store, box("mover"));
    EXPECT_EQ(store.static_count(), 2U);
    EXPECT_EQ(snapshot.static_count(), 1U);
    EXPECT_EQ(snapshot.live_moving_count(), 0U);
    EXPECT_FALSE(snapshot.find(BodyKey("wall_2")).has_value());
}

}  // namespace
