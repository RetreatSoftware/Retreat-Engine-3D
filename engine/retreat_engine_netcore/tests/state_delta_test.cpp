// The send budget, priority, removals and roster (port of net/state_delta/tests.rs).
#include "retreat_engine_netcore/state_delta.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace retreat::engine_netcore::testing {
namespace {

using Positions = std::map<std::string, coresdk_math::Vec3, std::less<>>;

BodyState body(const std::string& name, float x) {
    BodyState state;
    state.name = name;
    state.description = engine_api::PhysicsBody::dynamic_cube(1.0F);
    state.synced = engine_api::Replicated::full();
    state.translation = {x, 0.0F, 0.0F};
    return state;
}

engine_api::NetValue item(const std::string& entity, std::uint8_t value, std::size_t length) {
    return {.entity = entity, .id = "test.value", .version = 1, .data = std::vector<std::uint8_t>(length, value)};
}

ReplicatedState world(std::vector<BodyState> bodies, std::vector<engine_api::NetValue> values = {}) {
    std::ranges::sort(bodies, {}, &BodyState::name);
    std::ranges::sort(values, {}, [](const engine_api::NetValue& value) { return std::tie(value.entity, value.id); });
    return {.bodies = std::move(bodies), .values = std::move(values)};
}

SendContext budgeted(std::size_t budget) {
    SendContext context;
    context.budget = budget;
    return context;
}

SendContext unlimited() {
    return budgeted(std::numeric_limits<std::size_t>::max());
}

EncodedState encode(DeltaEncoder& encoder, const ReplicatedState& state, const SendContext& context = unlimited()) {
    const PreparedState prepared = prepare_state(state);
    return encoder.encode(whole_view(prepared), context);
}

// One broadcast as a client receives it: every chunk joined.
EncodedState received(const EncodedState& encoded) {
    EncodedState joined;
    joined.full = encoded.full;
    joined.roster = encoded.roster;
    for (StateLists& chunk : split_into_chunks(encoded)) {
        std::ranges::move(chunk.bodies, std::back_inserter(joined.lists.bodies));
        std::ranges::move(chunk.values, std::back_inserter(joined.lists.values));
        std::ranges::move(chunk.removed, std::back_inserter(joined.lists.removed));
        std::ranges::move(chunk.deferred, std::back_inserter(joined.lists.deferred));
    }
    return joined;
}

Assembled assemble(StateAssembler& assembler, std::uint64_t tick, const EncodedState& encoded) {
    std::optional<Assembled> whole = assembler.assemble(tick, encoded);
    EXPECT_TRUE(whole.has_value()) << "tick " << tick;
    return whole.has_value() ? std::move(*whole) : Assembled{};
}

// The bodies a client holds of a state: as quantized on the wire.
void expect_as_received(const ReplicatedState& got, const ReplicatedState& sent) {
    EXPECT_EQ(got.values, sent.values);
    ASSERT_EQ(got.bodies.size(), sent.bodies.size());
    for (std::size_t index = 0; index < got.bodies.size(); ++index) {
        const SentBody wire = quantize_body(sent.bodies[index]);
        const BodyState expected = dequantize_body(wire, *wire.shape);
        EXPECT_EQ(got.bodies[index].name, expected.name);
        EXPECT_EQ(got.bodies[index].translation, expected.translation);
        EXPECT_EQ(got.bodies[index].linear_velocity, expected.linear_velocity);
    }
}

std::vector<std::string> body_names(const EncodedState& encoded) {
    std::vector<std::string> names;
    names.reserve(encoded.lists.bodies.size());
    for (const SentBody& sent : encoded.lists.bodies) {
        names.push_back(sent.name);
    }
    return names;
}

std::size_t one_body_bytes(const std::string& name) {
    return prepare_body(body(name, 0.0F)).size + 2;
}

TEST(StateDelta, ARestingBodyIsListedAFewTimesThenOmitted) {
    DeltaEncoder encoder;
    const ReplicatedState state = world({body("a", 0.0F), body("b", 1.0F)});
    const EncodedState first = encode(encoder, state);
    EXPECT_TRUE(first.full);
    EXPECT_EQ(first.lists.bodies.size(), 2U);
    for (std::uint32_t index = 0; index < listed_unchanged_broadcasts; ++index) {
        const EncodedState listed = encode(encoder, state);
        EXPECT_FALSE(listed.full);
        EXPECT_EQ(body_names(listed), (std::vector<std::string>{"a", "b"})) << "still listed while the guard lasts";
    }
    EXPECT_TRUE(encode(encoder, state).lists.bodies.empty()) << "resting bodies are omitted";
    const ReplicatedState moved = world({body("a", 0.5F), body("b", 1.0F)});
    const EncodedState listed = encode(encoder, moved);
    ASSERT_EQ(body_names(listed), (std::vector<std::string>{"a"}));
    EXPECT_FALSE(listed.lists.bodies[0].shape.has_value()) << "the client knows its shape";
    for (int index = 0; index < 100; ++index) {
        EXPECT_FALSE(encode(encoder, moved).full) << "no periodic full state";
    }
}

TEST(StateDelta, EveryBroadcastFitsTheBudgetExceptWhatMustArrive) {
    DeltaEncoder encoder;
    constexpr std::size_t budget = 300;
    for (int tick = 0; tick < 200; ++tick) {
        std::vector<BodyState> bodies;
        bodies.reserve(40);
        for (int index = 0; index < 40; ++index) {
            bodies.push_back(
                body(std::format("body_{:02}", index), (static_cast<float>(tick) * 0.1F) + static_cast<float>(index)));
        }
        const EncodedState encoded = encode(encoder, world(bodies), budgeted(budget));
        if (!encoded.full) {
            EXPECT_LE(encoded.bytes, budget) << "tick " << tick;
            EXPECT_FALSE(encoded.lists.bodies.empty()) << "always at least one";
            EXPECT_EQ(encoded.lists.bodies.size() + encoded.lists.deferred.size(), 40U);
        }
    }
}

TEST(StateDelta, TheOwnCharacterComesFirstThenNearBeforeFar) {
    DeltaEncoder encoder;
    const Positions positions{
        {"own", {500.0F, 0.0F, 0.0F}}, {"near", {2.0F, 0.0F, 0.0F}}, {"far", {90.0F, 0.0F, 0.0F}}};
    SendContext context = budgeted(one_body_bytes("near") * 2);
    context.viewer = coresdk_math::Vec3{};
    context.must = {"own"};
    context.positions = &positions;
    const auto state_at = [](float x) { return world({body("own", x), body("near", x), body("far", x)}); };
    static_cast<void>(encode(encoder, state_at(0.0F), context));
    const EncodedState listed = encode(encoder, state_at(1.0F), context);
    EXPECT_EQ(body_names(listed), (std::vector<std::string>{"near", "own"}));
    EXPECT_EQ(listed.lists.deferred, (std::vector<std::uint16_t>{name_tag("far")}));
}

TEST(StateDelta, AFarEntityThatNeverFitsBesideNearOnesIsStillListedRegularly) {
    DeltaEncoder encoder;
    Positions positions{{"far", {200.0F, 0.0F, 0.0F}}};
    for (int index = 0; index < 10; ++index) {
        positions.emplace(std::format("near_{}", index), coresdk_math::Vec3{static_cast<float>(index), 0.0F, 0.0F});
    }
    // Three bodies, plus the deferred tags of the others (part of the budget).
    SendContext context = budgeted((one_body_bytes("near_0") * 3) + (positions.size() * 3));
    context.viewer = coresdk_math::Vec3{};
    context.positions = &positions;
    std::map<std::string, int> last_listed;
    std::map<std::string, int> longest_wait;
    for (int tick = 1; tick <= 400; ++tick) {
        std::vector<BodyState> bodies;
        bodies.reserve(positions.size());
        for (const auto& [name, at] : positions) {
            bodies.push_back(body(name, static_cast<float>(tick)));
        }
        for (const std::string& name : body_names(encode(encoder, world(bodies), context))) {
            longest_wait[name] = std::max(longest_wait[name], tick - last_listed[name]);
            last_listed[name] = tick;
        }
    }
    for (const auto& [name, at] : positions) {
        ASSERT_TRUE(longest_wait.contains(name)) << name;
        EXPECT_LE(longest_wait[name], 80) << name;
    }
    EXPECT_GT(longest_wait["far"], longest_wait["near_0"]);
}

TEST(StateDelta, PrivateValuesArriveEveryTimeTheyChangeWhateverTheBudget) {
    DeltaEncoder encoder;
    SendContext context = budgeted(0);
    context.must = {"bag"};
    for (std::uint8_t tick = 0; tick < 50; ++tick) {
        const EncodedState encoded =
            encode(encoder, world({body("other_a", tick), body("other_b", tick)}, {item("bag", tick, 200)}), context);
        EXPECT_TRUE(std::ranges::any_of(encoded.lists.values,
                                        [tick](const engine_api::NetValue& value) { return value.data[0] == tick; }))
            << "tick " << static_cast<int>(tick);
    }
}

TEST(StateDelta, AHeldBackEntityIsStaleOnTheClientUntilListedAndNothingIsLost) {
    DeltaEncoder encoder;
    StateAssembler assembler;
    const SendContext context = budgeted(one_body_bytes("a"));
    const Assembled first =
        assemble(assembler, 1, received(encode(encoder, world({body("a", 0.0F), body("b", 0.0F)}), context)));
    EXPECT_TRUE(first.in_step);
    EXPECT_TRUE(first.stale.empty());
    const ReplicatedState moved = world({body("a", 1.0F), body("b", 2.0F)});
    const EncodedState second = encode(encoder, moved, context);
    ASSERT_EQ(second.lists.bodies.size(), 1U) << "one fits";
    const Assembled held = assemble(assembler, 2, received(second));
    EXPECT_EQ(held.stale.size(), 1U) << "the other one is older than the tick";
    EXPECT_TRUE(held.in_step) << "held back is not out of step";
    const Assembled third = assemble(assembler, 3, received(encode(encoder, moved, context)));
    EXPECT_TRUE(third.in_step);
    expect_as_received(third.state, moved);
}

TEST(StateDelta, RemovalsAreExplicitRepeatedAndKeepTheRosterInStep) {
    DeltaEncoder encoder;
    StateAssembler assembler;
    ReplicatedState state =
        world({body("a", 0.0F), body("b", 1.0F)}, {item("a", 1, 4), item("b", 2, 4), item("c", 3, 4)});
    for (std::uint64_t tick = 1; tick <= 6; ++tick) {
        const Assembled whole = assemble(assembler, tick, received(encode(encoder, state)));
        EXPECT_TRUE(whole.in_step);
        expect_as_received(whole.state, state);
    }
    // `b` goes (body and value) and `c` loses its value: no full state needed.
    state = world({body("a", 0.0F)}, {item("a", 1, 4)});
    const EncodedState encoded = encode(encoder, state);
    EXPECT_FALSE(encoded.full);
    EXPECT_EQ(encoded.lists.removed,
              (std::vector<RemovedKey>{{.kind = RemovedKey::Kind::Entity, .entity = "b", .id = ""},
                                       {.kind = RemovedKey::Kind::Entity, .entity = "c", .id = ""}}));
    const Assembled whole = assemble(assembler, 7, received(encoded));
    EXPECT_TRUE(whole.in_step);
    expect_as_received(whole.state, state);
    std::uint32_t repeats = 0;
    for (int index = 0; index < 10; ++index) {
        repeats += encode(encoder, state).lists.removed.empty() ? 0U : 1U;
    }
    EXPECT_EQ(repeats, listed_unchanged_broadcasts) << "repeated against loss, then dropped";
}

TEST(StateDelta, AChangeWhoseEveryCopyWasLostPutsTheClientOutOfStepUntilAFullState) {
    DeltaEncoder encoder;
    StateAssembler assembler;
    const ReplicatedState state = world({body("a", 0.0F)}, {item("a", 1, 4)});
    for (std::uint64_t tick = 1; tick <= 6; ++tick) {
        static_cast<void>(assembler.assemble(tick, received(encode(encoder, state))));
    }
    const ReplicatedState changed = world({body("a", 0.0F)}, {item("a", 9, 4)});
    // The change and its guard copies are all lost.
    for (std::uint32_t index = 0; index <= listed_unchanged_broadcasts; ++index) {
        static_cast<void>(encode(encoder, changed));
    }
    const Assembled behind = assemble(assembler, 20, received(encode(encoder, changed)));
    EXPECT_FALSE(behind.in_step);
    encoder.request_full_state();
    const EncodedState full = encode(encoder, changed);
    EXPECT_TRUE(full.full);
    const Assembled whole = assemble(assembler, 21, received(full));
    EXPECT_TRUE(whole.in_step);
    expect_as_received(whole.state, changed);
}

TEST(StateDelta, ABodyWhoseShapeTheClientNeverGotPutsItOutOfStep) {
    DeltaEncoder encoder;
    StateAssembler assembler;
    static_cast<void>(assembler.assemble(1, received(encode(encoder, world({body("a", 0.0F)})))));
    static_cast<void>(encode(encoder, world({body("a", 0.0F), body("b", 0.0F)})));  // lost: it carried b's shape
    const Assembled whole =
        assemble(assembler, 3, received(encode(encoder, world({body("a", 0.0F), body("b", 1.0F)}))));
    EXPECT_FALSE(whole.in_step);
    EXPECT_EQ(whole.state.bodies.size(), 1U) << "b cannot be built without its shape";
}

TEST(StateDelta, TheAssemblerDiscardsOldStatesAndDeltasBeforeAFullState) {
    DeltaEncoder encoder;
    StateAssembler assembler;
    const ReplicatedState state = world({body("a", 0.0F)});
    const EncodedState full = encode(encoder, state);
    const EncodedState delta = encode(encoder, state);
    EXPECT_FALSE(assembler.assemble(2, received(delta)).has_value()) << "no baseline yet";
    EXPECT_TRUE(assembler.assemble(3, received(full)).has_value());
    EXPECT_FALSE(assembler.assemble(3, received(delta)).has_value()) << "not newer";
}

TEST(StateDelta, ChunksKeepOrderAndFitOneDatagram) {
    std::vector<BodyState> bodies;
    bodies.reserve(9);
    for (int index = 0; index < 9; ++index) {
        bodies.push_back(body(std::format("body_{}", index), 0.0F));
    }
    std::vector<engine_api::NetValue> values;
    values.reserve(40);
    for (int index = 0; index < 40; ++index) {
        values.push_back(item(std::format("entity_{:02}", index), 7, 100));
    }
    const ReplicatedState state = world(bodies, values);
    DeltaEncoder encoder;
    const EncodedState encoded = encode(encoder, state);
    const std::vector<StateLists> chunks = split_into_chunks(encoded);
    EXPECT_GT(chunks.size(), 2U);
    for (const StateLists& chunk : chunks) {
        engine_api::ByteWriter writer;
        for (const SentBody& sent : chunk.bodies) {
            write_sent_body(writer, sent);
        }
        for (const engine_api::NetValue& value : chunk.values) {
            write_net_value(writer, value);
        }
        EXPECT_LE(writer.bytes().size(), max_state_payload_bytes);
        EXPECT_LE(chunk.bodies.size(), max_bodies_per_state_message);
    }
    StateAssembler assembler;
    const Assembled whole = assemble(assembler, 1, received(encoded));
    expect_as_received(whole.state, state);
    EXPECT_EQ(split_into_chunks(EncodedState{}).size(), 1U) << "at least one message";
}

TEST(StateDelta, AHeldBackEntityIsTakenWholeFromTheOwnState) {
    // `a` gained a value here that the server's held-back copy lacks, and lost one it still has.
    ReplicatedState server = world({body("a", 1.0F)}, {item("a", 1, 2), item("b", 2, 2)});
    server.values[0].id = "test.old";
    const ReplicatedState own = world({body("a", 5.0F)}, {item("a", 9, 2)});
    keep_own_stale(server, own, {"a", "b"});
    ASSERT_EQ(server.bodies.size(), 1U);
    EXPECT_EQ(server.bodies[0].translation.x, 5.0F);
    EXPECT_EQ(server.values, (std::vector<engine_api::NetValue>{item("a", 9, 2), item("b", 2, 2)}))
        << "b is unknown here: the server's stays";
}

}  // namespace
// The send cost: what a client only sees costs no encode and no search, however much it sees (32 clients each saw
// 530 module values and were sent 20; encoding and searching them all again was most of the server's send).
TEST(StateDelta, ARestingViewIsNotEncodedOrSearchedAgain) {
    ReplicatedState state;
    for (int index = 0; index < 200; ++index) {
        state.values.push_back(
            {.entity = "entity_with_a_long_name_" + std::to_string(1000 + index), .id = "test.value", .data = {1, 2}});
    }
    const PreparedState prepared = prepare_state(state);
    EXPECT_EQ(prepared.encodes, state.values.size());
    DeltaEncoder encoder;
    SendContext context;
    context.budget = 1'000'000;
    const EncodedState first = encoder.encode(whole_view(prepared), context);
    EXPECT_EQ(first.lists.values.size(), 200U);
    EXPECT_EQ(encoder.name_searches(), 200U) << "once each, when new to the client";
    for (std::uint32_t broadcast = 0; broadcast < listed_unchanged_broadcasts; ++broadcast) {
        static_cast<void>(encoder.encode(whole_view(prepared), context));
    }
    const EncodedState resting = encoder.encode(whole_view(prepared), context);
    EXPECT_TRUE(resting.lists.values.empty());
    EXPECT_EQ(resting.encodes, 0U);
    state.values[7].data = {3};
    const PreparedState changed = prepare_state(state);
    const EncodedState one = encoder.encode(whole_view(changed), context);
    EXPECT_EQ(one.lists.values.size(), 1U);
    EXPECT_EQ(one.encodes, 3U) << "the value itself, and its tag counted while it waited";
    EXPECT_EQ(encoder.name_searches(), 200U);
}

}  // namespace retreat::engine_netcore::testing
