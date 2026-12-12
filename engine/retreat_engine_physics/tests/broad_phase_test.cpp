#include "retreat_engine_physics/broad_phase.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace retreat::engine_physics;
using retreat::coresdk_math::Vec3;

// A fixed LCG: the tests never use <random> distributions.
class Lcg {
public:
    explicit Lcg(std::uint32_t seed) : state_(seed) {}
    std::uint32_t next() {
        state_ = (state_ * 1664525U) + 1013904223U;
        return state_ >> 8;
    }
    float unit() {
        return static_cast<float>(next()) / 16777216.0F;
    }

private:
    std::uint32_t state_;
};

struct Spec {
    std::string name;
    BodyKind kind = BodyKind::Dynamic;
    Shape shape;
    Vec3 position;
    Vec3 linear;
    bool asleep = false;
};

std::vector<Spec> random_scene(std::uint32_t seed, int movers, int statics) {
    Lcg random(seed);
    std::vector<Spec> specs;
    for (int i = 0; i < movers; ++i) {
        Spec spec;
        spec.name = "m" + std::to_string(i);
        const float size = 0.3F + (random.unit() * 0.7F);
        spec.shape = i % 3 == 0 ? Shape::ball(size / 2.0F) : Shape::cuboid({size / 2.0F, size / 2.0F, size / 2.0F});
        spec.position = {(random.unit() * 20.0F) - 10.0F, random.unit() * 3.0F, (random.unit() * 20.0F) - 10.0F};
        spec.linear = {(random.unit() * 4.0F) - 2.0F, 0.0F, 0.0F};
        spec.asleep = i % 7 == 0;
        specs.push_back(spec);
    }
    for (int i = 0; i < statics; ++i) {
        Spec spec;
        spec.name = "s" + std::to_string(i);
        spec.kind = BodyKind::Fixed;
        // Mostly small, some wide enough to span many grid cells, one large enough to be "large".
        const float width = i == 0 ? 3000.0F : (i % 10 == 0 ? 60.0F : 0.5F + random.unit());
        spec.shape = Shape::cuboid({width, 0.5F, 0.5F + random.unit()});
        spec.position = {(random.unit() * 40.0F) - 20.0F, random.unit() * 2.0F, (random.unit() * 40.0F) - 20.0F};
        specs.push_back(spec);
    }
    return specs;
}

BodyStore build(const std::vector<Spec>& specs, const std::vector<std::size_t>& order) {
    BodyStore store;
    for (const std::size_t index : order) {
        const Spec& spec = specs[index];
        const auto id = store.add({.key = BodyKey(spec.name),
                                   .kind = spec.kind,
                                   .shape = spec.shape,
                                   .shape_offset = {},
                                   .position = spec.position,
                                   .rotation = {}});
        EXPECT_TRUE(id.has_value());
        if (spec.kind != BodyKind::Fixed) {
            EXPECT_TRUE(store.set_linear_velocity(*id, spec.linear).has_value());
            EXPECT_TRUE(store.set_asleep(*id, spec.asleep).has_value());
        }
    }
    return store;
}

using NamePairs = std::vector<std::pair<std::string, std::string>>;

NamePairs names_of(const BodyStore& store, const std::vector<BodyPair>& pairs) {
    const auto name = [&store](BodyId id) {
        return id.is_static() ? store.static_body(id).key.text() : store.moving(id).key.text();
    };
    NamePairs out;
    for (const BodyPair& pair : pairs) {
        out.emplace_back(name(pair.first), name(pair.second));
    }
    return out;
}

// The answer by testing every pair, sorted the documented way (by key ranks).
NamePairs brute_force(const BodyStore& store, const BroadPhaseSettings& settings) {
    struct Item {
        BodyId id;
        Aabb box;
        bool awake = false;
    };
    std::vector<Item> movers;
    std::vector<Item> statics;
    for (std::uint32_t slot = 0; slot < store.moving_slots().size(); ++slot) {
        const MovingBody& body = store.moving_slots()[slot];
        if (!body.alive) {
            continue;
        }
        const float grow =
            settings.contact_margin +
            (body.asleep ? 0.0F : std::min(length(body.linear) * settings.tick_seconds, settings.max_speed_margin));
        movers.push_back({.id = BodyId::moving(slot),
                          .box = grown(bounds_of(body.shape, body.center(), body.rotation), grow),
                          .awake = !body.asleep});
    }
    for (std::uint32_t index = 0; index < store.static_count(); ++index) {
        const StaticBody& body = store.static_body(BodyId::fixed(index));
        statics.push_back(
            {.id = BodyId::fixed(index), .box = bounds_of(body.shape, body.center, body.rotation), .awake = false});
    }
    struct Ranked {
        std::uint32_t a = 0;
        std::uint32_t kind = 0;
        std::uint32_t b = 0;
        BodyPair pair;
    };
    std::vector<Ranked> ranked;
    for (const Item& x : movers) {
        for (const Item& y : movers) {
            if (store.rank_of(x.id) < store.rank_of(y.id) && (x.awake || y.awake) && overlaps(x.box, y.box)) {
                ranked.push_back({.a = store.rank_of(x.id),
                                  .kind = 0,
                                  .b = store.rank_of(y.id),
                                  .pair = {.first = x.id, .second = y.id}});
            }
        }
        for (const Item& s : statics) {
            if (x.awake && overlaps(x.box, s.box)) {
                ranked.push_back({.a = store.rank_of(x.id),
                                  .kind = 1,
                                  .b = store.rank_of(s.id),
                                  .pair = {.first = x.id, .second = s.id}});
            }
        }
    }
    std::ranges::sort(ranked, [](const Ranked& l, const Ranked& r) {
        return std::pair{l.a, std::pair{l.kind, l.b}} < std::pair{r.a, std::pair{r.kind, r.b}};
    });
    std::vector<BodyPair> pairs;
    pairs.reserve(ranked.size());
    for (const Ranked& r : ranked) {
        pairs.push_back(r.pair);
    }
    return names_of(store, pairs);
}

std::vector<std::size_t> shuffled(std::size_t count, std::uint32_t seed) {
    std::vector<std::size_t> order(count);
    for (std::size_t i = 0; i < count; ++i) {
        order[i] = i;
    }
    Lcg random(seed);
    for (std::size_t i = count; i > 1; --i) {
        std::swap(order[i - 1], order[random.next() % i]);
    }
    return order;
}

TEST(PhysicsBroadPhase, FindsExactlyTheTouchingPairsInKeyOrder) {
    const BroadPhaseSettings settings;
    for (std::uint32_t seed = 1; seed <= 6; ++seed) {
        const std::vector<Spec> specs = random_scene(seed, 120, 90);
        const BodyStore store = build(specs, shuffled(specs.size(), seed));
        const NamePairs found = names_of(store, find_pairs(store, settings));
        EXPECT_FALSE(found.empty());
        EXPECT_EQ(found, brute_force(store, settings)) << "seed " << seed;
    }
}

TEST(PhysicsBroadPhase, PairListsAreIdenticalWhateverTheAddOrder) {
    const BroadPhaseSettings settings;
    const std::vector<Spec> specs = random_scene(99, 150, 120);
    std::vector<std::size_t> in_order(specs.size());
    for (std::size_t i = 0; i < in_order.size(); ++i) {
        in_order[i] = i;
    }
    const BodyStore reference_store = build(specs, in_order);
    const NamePairs reference = names_of(reference_store, find_pairs(reference_store, settings));
    ASSERT_GT(reference.size(), 50U);
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        const BodyStore store = build(specs, shuffled(specs.size(), seed));
        EXPECT_EQ(names_of(store, find_pairs(store, settings)), reference) << "shuffle " << seed;
    }
    // Reverse order too (statics first, movers last, and the opposite).
    std::ranges::reverse(in_order);
    const BodyStore reversed = build(specs, in_order);
    EXPECT_EQ(names_of(reversed, find_pairs(reversed, settings)), reference);
}

TEST(PhysicsBroadPhase, RemovingAndReAddingABodyChangesNothing) {
    const BroadPhaseSettings settings;
    const std::vector<Spec> specs = random_scene(7, 80, 40);
    std::vector<std::size_t> order(specs.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    BodyStore store = build(specs, order);
    const NamePairs before = names_of(store, find_pairs(store, settings));
    for (const std::string name : {"m3", "m40", "m0"}) {
        const Spec& spec = specs[std::stoul(name.substr(1))];
        ASSERT_TRUE(store.remove(*store.find(BodyKey(name))).has_value());
        const auto id = store.add({.key = BodyKey(name),
                                   .kind = spec.kind,
                                   .shape = spec.shape,
                                   .shape_offset = {},
                                   .position = spec.position,
                                   .rotation = {}});
        ASSERT_TRUE(id.has_value());
        ASSERT_TRUE(store.set_linear_velocity(*id, spec.linear).has_value());
        ASSERT_TRUE(store.set_asleep(*id, spec.asleep).has_value());
    }
    EXPECT_EQ(names_of(store, find_pairs(store, settings)), before);
}

TEST(PhysicsBroadPhase, ASleeperIsFoundByAnAwakeBodyButNotBySleepersOrStatics) {
    BodyStore store;
    const auto add = [&store](const char* name, BodyKind kind, Vec3 position) {
        return *store.add({.key = BodyKey(name),
                           .kind = kind,
                           .shape = Shape::cuboid({0.5F, 0.5F, 0.5F}),
                           .shape_offset = {},
                           .position = position,
                           .rotation = {}});
    };
    const BodyId sleeper_a = add("sleeper_a", BodyKind::Dynamic, {0.0F, 0.0F, 0.0F});
    const BodyId sleeper_b = add("sleeper_b", BodyKind::Dynamic, {0.9F, 0.0F, 0.0F});
    const BodyId sleeper_on_floor = add("sleeper_floor", BodyKind::Dynamic, {50.0F, 0.0F, 0.0F});
    add("floor", BodyKind::Fixed, {50.0F, -0.9F, 0.0F});
    for (const BodyId id : {sleeper_a, sleeper_b, sleeper_on_floor}) {
        ASSERT_TRUE(store.set_asleep(id, true).has_value());
    }
    EXPECT_TRUE(find_pairs(store, {}).empty());
    add("walker", BodyKind::Dynamic, {1.8F, 0.0F, 0.0F});  // awake, touches sleeper_b only
    const NamePairs pairs = names_of(store, find_pairs(store, {}));
    ASSERT_EQ(pairs.size(), 1U);
    EXPECT_EQ(pairs[0], (std::pair<std::string, std::string>{"sleeper_b", "walker"}));
}

TEST(PhysicsBroadPhase, FindsStaticsAcrossNegativeCellsAndHugeBodies) {
    BodyStore store;
    const auto add = [&store](const char* name, BodyKind kind, Vec3 half, Vec3 position) {
        return *store.add({.key = BodyKey(name),
                           .kind = kind,
                           .shape = Shape::cuboid(half),
                           .shape_offset = {},
                           .position = position,
                           .rotation = {}});
    };
    add("far_negative", BodyKind::Fixed, {1.0F, 1.0F, 1.0F}, {-1000.0F, 0.0F, -1000.0F});
    add("huge_floor", BodyKind::Fixed, {100000.0F, 0.5F, 100000.0F}, {0.0F, -0.5F, 0.0F});
    add("on_cell_edge", BodyKind::Fixed, {0.5F, 0.5F, 0.5F}, {-8.0F, 0.0F, 8.0F});
    add("mover_a", BodyKind::Dynamic, {0.5F, 0.5F, 0.5F}, {-1000.0F, 0.0F, -1000.0F});
    add("mover_b", BodyKind::Dynamic, {0.5F, 0.5F, 0.5F}, {-8.2F, 0.0F, 8.2F});
    add("mover_c", BodyKind::Dynamic, {0.5F, 0.5F, 0.5F}, {0.0F, 0.2F, 0.0F});
    add("mover_giant", BodyKind::Dynamic, {5000.0F, 0.1F, 5000.0F}, {0.0F, 3.0F, 0.0F});
    const NamePairs pairs = names_of(store, find_pairs(store, {}));
    const NamePairs expected = {{"mover_a", "far_negative"},
                                {"mover_a", "huge_floor"},
                                {"mover_b", "huge_floor"},
                                {"mover_b", "on_cell_edge"},
                                {"mover_c", "huge_floor"}};
    // mover_giant (y 2.9..3.1) touches nothing static but the movers' pairs include it: check statics only.
    NamePairs static_pairs;
    for (const auto& pair : pairs) {
        if (pair.second.starts_with("far") || pair.second.starts_with("huge") || pair.second.starts_with("on_")) {
            static_pairs.push_back(pair);
        }
    }
    EXPECT_EQ(static_pairs, expected);
}

TEST(PhysicsBroadPhase, FastBodiesReachFartherThroughTheirSpeedMargin) {
    BodyStore store;
    const BodyId fast = *store.add({.key = BodyKey("fast"),
                                    .kind = BodyKind::Dynamic,
                                    .shape = Shape::ball(0.5F),
                                    .shape_offset = {},
                                    .position = {},
                                    .rotation = {}});
    const auto wall = store.add({.key = BodyKey("wall"),
                                 .kind = BodyKind::Fixed,
                                 .shape = Shape::cuboid({0.1F, 2.0F, 2.0F}),
                                 .shape_offset = {},
                                 .position = {1.5F, 0.0F, 0.0F},
                                 .rotation = {}});
    ASSERT_TRUE(wall.has_value());
    EXPECT_TRUE(find_pairs(store, {}).empty());
    ASSERT_TRUE(store.set_linear_velocity(fast, {64.0F, 0.0F, 0.0F}).has_value());  // one metre per tick
    EXPECT_EQ(find_pairs(store, {}).size(), 1U);
}

}  // namespace
