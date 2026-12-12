// The contact cache: warm starting, order, sleepers, removal, and the same bits whatever the add order.

#include "retreat_engine_physics/contact_cache.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

#include "retreat_engine_physics/broad_phase.hpp"
#include "test_scene.hpp"

namespace {

using namespace retreat::engine_physics;
using retreat::coresdk_math::quat_from_axis_angle;
using retreat::coresdk_math::Vec3;
using test::add;
using test::body;

const BroadPhaseSettings settings;

void update(ContactCache& cache, const BodyStore& store) {
    cache.update(store, find_pairs(store, settings), settings);
}

[[nodiscard]] std::string key_of(const BodyStore& store, BodyId id) {
    return id.is_static() ? store.static_body(id).key.text() : store.moving(id).key.text();
}

[[nodiscard]] std::vector<std::string> pair_names(const BodyStore& store, const ContactCache& cache) {
    std::vector<std::string> names;
    for (const Contact& contact : cache.contacts()) {
        names.push_back(key_of(store, contact.first) + "-" + key_of(store, contact.second));
    }
    return names;
}

// Marks every point with a number derived from its place, so a carried impulse can be recognized.
void mark(ContactCache& cache) {
    float next = 1.0F;
    for (Contact& contact : cache.contacts_for_solver()) {
        for (int i = 0; i < contact.count; ++i) {
            contact.points[static_cast<std::size_t>(i)].normal_impulse = next++;
        }
    }
}

[[nodiscard]] std::vector<float> impulses(const ContactCache& cache) {
    std::vector<float> result;
    for (const Contact& contact : cache.contacts()) {
        for (int i = 0; i < contact.count; ++i) {
            result.push_back(contact.points[static_cast<std::size_t>(i)].normal_impulse);
        }
    }
    return result;
}

[[nodiscard]] Shape cube() {
    return Shape::cuboid({0.5F, 0.5F, 0.5F});
}

[[nodiscard]] BodyStore stack() {
    BodyStore store;
    static_cast<void>(
        add(store, body("floor", BodyKind::Fixed, Shape::cuboid({5.0F, 0.5F, 5.0F}), {0.0F, -0.5F, 0.0F})));
    static_cast<void>(add(store, body("m", BodyKind::Dynamic, cube(), {0.0F, 0.499F, 0.0F})));
    static_cast<void>(add(store, body("n", BodyKind::Dynamic, cube(), {0.0F, 1.498F, 0.0F})));
    return store;
}

TEST(ContactCache, CarriesImpulsesByFeature) {
    BodyStore store = stack();
    ContactCache cache;
    update(cache, store);
    EXPECT_EQ(pair_names(store, cache), (std::vector<std::string>{"m-n", "m-floor"}));
    EXPECT_EQ(impulses(cache), std::vector<float>(8, 0.0F));
    mark(cache);
    const std::vector<float> marked = impulses(cache);
    ASSERT_TRUE(store.set_position(*store.find(BodyKey("n")), {0.001F, 1.498F, 0.0F}).has_value());
    update(cache, store);
    EXPECT_EQ(impulses(cache), marked);
}

TEST(ContactCache, ABodyThatSortsFirstDoesNotDisturbTheOthers) {
    BodyStore store = stack();
    ContactCache cache;
    update(cache, store);
    mark(cache);
    const std::vector<float> marked = impulses(cache);
    static_cast<void>(add(store, body("a", BodyKind::Dynamic, cube(), {3.0F, 0.499F, 0.0F})));
    update(cache, store);
    EXPECT_EQ(pair_names(store, cache), (std::vector<std::string>{"a-floor", "m-n", "m-floor"}));
    const std::vector<float> after = impulses(cache);
    EXPECT_EQ(std::vector<float>(after.begin() + 4, after.end()), marked);
}

TEST(ContactCache, AReusedSlotStartsCold) {
    BodyStore store = stack();
    ContactCache cache;
    update(cache, store);
    mark(cache);
    const BodyId old = *store.find(BodyKey("n"));
    ASSERT_TRUE(store.remove(old).has_value());
    const BodyId reused = add(store, body("n", BodyKind::Dynamic, cube(), {0.0F, 1.498F, 0.0F}));
    EXPECT_EQ(reused.index(), old.index());
    EXPECT_FALSE(store.is_live(old));
    update(cache, store);
    const std::vector<float> after = impulses(cache);
    EXPECT_EQ(std::vector<float>(after.begin(), after.begin() + 4), std::vector<float>(4, 0.0F));
    EXPECT_NE(after.back(), 0.0F) << "the floor contact of the untouched body keeps its impulses";
}

TEST(ContactCache, KeepsTheContactsOfSleepersUntilOneWakes) {
    BodyStore store = stack();
    ContactCache cache;
    update(cache, store);
    mark(cache);
    const std::vector<float> marked = impulses(cache);
    const BodyId m = *store.find(BodyKey("m"));
    const BodyId n = *store.find(BodyKey("n"));
    ASSERT_TRUE(store.set_asleep(m, true).has_value());
    ASSERT_TRUE(store.set_asleep(n, true).has_value());
    EXPECT_TRUE(find_pairs(store, settings).empty());
    update(cache, store);
    update(cache, store);
    EXPECT_EQ(impulses(cache), marked);
    // Writing a pose wakes: the contacts are computed again.
    ASSERT_TRUE(store.set_position(n, {0.0F, 3.0F, 0.0F}).has_value());
    EXPECT_FALSE(store.moving(n).asleep);
    update(cache, store);
    EXPECT_EQ(pair_names(store, cache), (std::vector<std::string>{"m-floor"}));
}

TEST(ContactCache, ForgetsABodyAndNamesWhoTouchedIt) {
    const BodyStore store = stack();
    ContactCache cache;
    update(cache, store);
    std::vector<BodyId> touched;
    cache.forget_body(*store.find(BodyKey("m")), touched);
    EXPECT_EQ(touched, std::vector<BodyId>{*store.find(BodyKey("n"))});
    EXPECT_TRUE(cache.contacts().empty());
}

TEST(ContactCache, ContactsReachAsFarAsTheSpeed) {
    BodyStore store;
    static_cast<void>(
        add(store, body("floor", BodyKind::Fixed, Shape::cuboid({5.0F, 0.5F, 5.0F}), {0.0F, -0.5F, 0.0F})));
    const BodyId m = add(store, body("m", BodyKind::Dynamic, cube(), {0.0F, 0.8F, 0.0F}));
    ContactCache cache;
    update(cache, store);
    EXPECT_TRUE(cache.contacts().empty());
    ASSERT_TRUE(store.set_linear_velocity(m, {0.0F, -30.0F, 0.0F}).has_value());
    update(cache, store);
    ASSERT_EQ(cache.contacts().size(), 1U);
    EXPECT_NEAR(cache.contacts()[0].points[0].point.separation, 0.3F, 1e-5F);
}

// A heap of every shape, some rotated, over a tiled floor; `order` permutes the add order.
[[nodiscard]] std::vector<BodyDesc> heap() {
    std::vector<BodyDesc> bodies;
    for (int x = 0; x < 3; ++x) {
        for (int z = 0; z < 3; ++z) {
            bodies.push_back(body("tile" + std::to_string((x * 3) + z), BodyKind::Fixed,
                                  Shape::cuboid({1.0F, 0.5F, 1.0F}),
                                  {static_cast<float>(x) * 2.0F, -0.5F, static_cast<float>(z) * 2.0F}));
        }
    }
    for (int i = 0; i < 40; ++i) {
        const Shape shape = i % 3 == 0 ? cube() : (i % 3 == 1 ? Shape::ball(0.4F) : Shape::capsule(0.3F, 0.25F));
        const float angle = 0.37F * static_cast<float>(i);
        const int layer = i / 14;
        bodies.push_back(body("body" + std::to_string(i), BodyKind::Dynamic, shape,
                              {0.55F * static_cast<float>(i % 7), 0.35F + (0.45F * static_cast<float>(layer)),
                               0.6F * static_cast<float>(i % 5)},
                              quat_from_axis_angle({0.6F, 0.0F, 0.8F}, angle)));
    }
    return bodies;
}

// FNV-1a 64 over the contacts in cache order: keys and every bit, never a slot.
[[nodiscard]] std::uint64_t hash_of(const BodyStore& store, const ContactCache& cache) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    const auto byte = [&hash](std::uint8_t value) { hash = (hash ^ value) * 0x100000001b3ULL; };
    const auto word = [&byte](std::uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8) {
            byte(static_cast<std::uint8_t>(value >> shift));
        }
    };
    const auto number = [&word](float value) { word(std::bit_cast<std::uint32_t>(value)); };
    const auto vector = [&number](Vec3 v) {
        number(v.x);
        number(v.y);
        number(v.z);
    };
    for (const Contact& contact : cache.contacts()) {
        for (const BodyId id : {contact.first, contact.second}) {
            for (const char c : key_of(store, id)) {
                byte(static_cast<std::uint8_t>(c));
            }
            byte(0);
        }
        vector(contact.normal);
        byte(contact.axis);
        for (int i = 0; i < contact.count; ++i) {
            const CachedPoint& point = contact.points[static_cast<std::size_t>(i)];
            vector(point.point.position);
            number(point.point.separation);
            word(point.point.feature);
            number(point.normal_impulse);
        }
    }
    return hash;
}

// Three ticks of the heap drifting down, with impulses marked in between.
[[nodiscard]] std::uint64_t run_heap(const std::vector<BodyDesc>& bodies, std::size_t& contacts) {
    BodyStore store;
    for (const BodyDesc& desc : bodies) {
        static_cast<void>(add(store, desc));
    }
    ContactCache cache;
    for (int tick = 0; tick < 3; ++tick) {
        update(cache, store);
        mark(cache);
        for (const BodyDesc& desc : bodies) {
            if (desc.kind == BodyKind::Fixed) {
                continue;
            }
            const BodyId id = *store.find(desc.key);
            EXPECT_TRUE(store.set_position(id, store.moving(id).position + Vec3{0.004F, -0.006F, 0.002F}).has_value());
        }
    }
    update(cache, store);
    contacts = cache.contacts().size();
    return hash_of(store, cache);
}

// Recorded once; the same on every preset. Change it only for an intended change of the narrow phase.
constexpr std::uint64_t golden_heap_hash = 11601421014160063175ULL;

TEST(ContactCache, SameBitsForEveryAddOrderAndTarget) {
    std::vector<BodyDesc> bodies = heap();
    std::size_t contacts = 0;
    const std::uint64_t forward = run_heap(bodies, contacts);
    EXPECT_GT(contacts, 60U);
    std::ranges::reverse(bodies);
    EXPECT_EQ(run_heap(bodies, contacts), forward);
    std::ranges::rotate(bodies, bodies.begin() + 17);
    EXPECT_EQ(run_heap(bodies, contacts), forward);
    EXPECT_EQ(forward, golden_heap_hash) << std::hex << forward;
}

}  // namespace
