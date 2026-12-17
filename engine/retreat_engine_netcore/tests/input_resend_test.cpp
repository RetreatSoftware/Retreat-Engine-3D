// The tests of net/input_resend.rs, and the message round trips.
#include "retreat_engine_netcore/input_resend.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <string>
#include <vector>

namespace retreat::engine_netcore {
namespace {

std::vector<std::uint64_t> numbers(const std::vector<InputEntry>& entries) {
    std::vector<std::uint64_t> result;
    result.reserve(entries.size());
    for (const InputEntry& entry : entries) {
        result.push_back(entry.seq);
    }
    return result;
}

std::vector<std::uint64_t> range(std::uint64_t first, std::uint64_t last) {
    std::vector<std::uint64_t> result;
    for (std::uint64_t value = first; value <= last; ++value) {
        result.push_back(value);
    }
    return result;
}

void push(UnacknowledgedInputs& waiting, std::uint64_t tick, const std::string& line) {
    EXPECT_TRUE(waiting.push(tick, {line}).has_value());
}

// `count` inputs, one per tick from tick 1, with lines of a few lengths (a movement line).
UnacknowledgedInputs backlog(std::uint64_t count) {
    UnacknowledgedInputs waiting;
    for (std::uint64_t tick = 1; tick <= count; ++tick) {
        std::string value;
        for (std::uint64_t repeat = 0; repeat < tick % 7; ++repeat) {
            value += "0.12345";
        }
        push(waiting, tick, std::format("movement.input {} {}", value, tick));
    }
    return waiting;
}

std::size_t encoded_bytes(const Input& input) {
    return encode_client_message(input).size();
}

InputEntry entry(std::uint64_t seq, std::uint64_t tick) {
    return InputEntry{.seq = seq, .tick = tick, .lines = {"a"}};
}

TEST(InputResend, InputsWithLinesAreNumberedAndRepeatUntilAcknowledged) {
    UnacknowledgedInputs waiting;
    push(waiting, 5, "chest.open");
    EXPECT_TRUE(waiting.push(6, {}).has_value());
    push(waiting, 7, "movement.input 1 0");
    const Input message = waiting.message(8);
    EXPECT_EQ(numbers(message.entries), range(1, 2)) << "empty ticks get no number";
    EXPECT_EQ(message.newest, 2U);
    EXPECT_EQ(numbers(waiting.message(9).entries), range(1, 2)) << "repeated in the next message";
    waiting.acknowledge(1);
    EXPECT_EQ(numbers(waiting.message(10).entries), range(2, 2));
    waiting.acknowledge(9);
    EXPECT_TRUE(waiting.empty()) << "an acknowledgement beyond the newest is the newest";
    push(waiting, 11, "next");
    EXPECT_EQ(numbers(waiting.message(11).entries), range(3, 3));
}

TEST(InputResend, OnlyEntriesCarriedAgainCountAsRepeated) {
    UnacknowledgedInputs waiting;
    push(waiting, 1, "a");
    push(waiting, 2, "b");
    EXPECT_EQ(waiting.message(2).entries.size(), 2U);
    EXPECT_EQ(waiting.repeated_bytes(), 0U) << "the first message with each entry is not a repeat";
    push(waiting, 3, "c");
    const std::uint64_t before = waiting.repeated_bytes();
    EXPECT_EQ(waiting.message(3).entries.size(), 3U);
    EXPECT_GT(waiting.repeated_bytes(), before) << "a and b went out again";
    waiting.acknowledge(3);
    const std::uint64_t after = waiting.repeated_bytes();
    EXPECT_TRUE(waiting.message(4).entries.empty());
    EXPECT_EQ(waiting.repeated_bytes(), after) << "nothing left to repeat";
}

TEST(InputResend, ConsecutiveMessagesSweepABacklogLargerThanOneMessage) {
    UnacknowledgedInputs waiting = backlog(200);
    std::vector<std::uint64_t> covered;
    for (std::uint64_t tick = 201; tick < 400 && (covered.empty() || covered.back() != 200); ++tick) {
        const Input message = waiting.message(tick);
        EXPECT_LE(encoded_bytes(message), input_message_budget_bytes);
        const std::vector<std::uint64_t> run = numbers(message.entries);
        ASSERT_FALSE(run.empty());
        EXPECT_TRUE(run.size() > 10 || run.back() == 200);
        EXPECT_EQ(run, range(run.front(), run.back()));
        covered.insert(covered.end(), run.begin(), run.end());
    }
    EXPECT_EQ(covered, range(1, 200)) << "every input once per sweep, in order";
    EXPECT_EQ(waiting.message(999).entries.front().seq, 1U) << "then the sweep starts again at the oldest";
    waiting.acknowledge(150);
    EXPECT_EQ(waiting.message(1000).entries.front().seq, 151U) << "acknowledged inputs are never sent";
}

TEST(InputResend, AMessageIsTheLongestRunThatFitsWhateverTheLineLengths) {
    const std::vector<std::pair<std::uint64_t, std::uint64_t>> cases{
        {1, 5}, {40, 300}, {300, 70'000}, {3000, 9'000'000}};
    for (const auto& [count, tick] : cases) {
        UnacknowledgedInputs waiting = backlog(count);
        const Input message = waiting.message(tick);
        const std::size_t sent = message.entries.size();
        std::size_t bytes = 0;
        for (const InputEntry& one : message.entries) {
            bytes += encoded_entry_bytes(one);
        }
        EXPECT_LE(encoded_bytes(message), input_message_budget_bytes);
        EXPECT_EQ(encoded_bytes(message), input_message_bytes(tick, count, sent, bytes)) << "computed = encoded";
        if (sent < count) {
            // The next input of the run, rebuilt as backlog() made it.
            UnacknowledgedInputs rest = backlog(count);
            rest.acknowledge(sent);
            const InputEntry next = rest.message(tick).entries.front();
            EXPECT_GT(input_message_bytes(tick, count, sent + 1, bytes + encoded_entry_bytes(next)),
                      input_message_budget_bytes)
                << "one more input would still have fitted (" << count << " kept)";
        } else {
            EXPECT_EQ(numbers(message.entries), range(1, count));
        }
    }
}

TEST(InputResend, AnInputTooLargeForOneMessageIsDroppedWithAReason) {
    UnacknowledgedInputs waiting;
    const std::vector<std::string> huge(4, std::string(400, 'x'));
    const std::expected<void, std::string> result = waiting.push(3, huge);
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().find("tick 3"), std::string::npos) << result.error();
    EXPECT_NE(result.error().find("bytes"), std::string::npos) << result.error();
    EXPECT_EQ(waiting.too_large_dropped(), 1U);
    EXPECT_TRUE(waiting.empty());
    push(waiting, 4, "small");
    EXPECT_EQ(numbers(waiting.message(4).entries), range(1, 1)) << "a dropped input took no number";
}

TEST(InputResend, TheServerPassesEachInputOnOnceAndCountsWhatALaterMessageBrought) {
    ReceivedInputs received;
    TakenInputs taken = received.take_new(5, {entry(1, 4), entry(2, 5)});
    EXPECT_EQ(numbers(taken.fresh), range(1, 2));
    EXPECT_EQ(taken.recovered, 1U);
    EXPECT_TRUE(received.take_new(4, {entry(1, 4)}).fresh.empty());
    taken = received.take_new(6, {entry(2, 5), entry(3, 6)});
    EXPECT_EQ(numbers(taken.fresh), range(3, 3));
    EXPECT_EQ(taken.recovered, 0U);
    EXPECT_EQ(received.through(), 3U);
    EXPECT_TRUE(received.has_all(3));
    EXPECT_FALSE(received.has_all(4));
}

TEST(InputResend, TheServerHoldsARunThatCameBeforeAnEarlierOneAndRunsAllInOrder) {
    ReceivedInputs received;
    EXPECT_TRUE(received.take_new(10, {entry(4, 4), entry(5, 5), entry(6, 6)}).fresh.empty());
    EXPECT_EQ(received.through(), 0U) << "nothing is acknowledged past a gap";
    const TakenInputs taken = received.take_new(11, {entry(1, 1), entry(2, 2), entry(3, 3)});
    EXPECT_EQ(numbers(taken.fresh), range(1, 6));
    EXPECT_EQ(received.through(), 6U);
    EXPECT_TRUE(received.take_new(12, {entry(6 + max_held_inputs + 1, 12)}).fresh.empty());
    EXPECT_EQ(received.held_count(), 0U);
}

TEST(Messages, EveryMessageRoundTrips) {
    const std::vector<ClientMessage> from_client{
        Hello{.nonce = 7, .token = std::nullopt, .resume_of = std::nullopt},
        Hello{.nonce = UINT64_MAX, .token = "alice", .resume_of = 3},
        Input{.tick = 9, .newest = 2, .entries = {entry(1, 8), entry(2, 9)}},
    };
    for (const ClientMessage& message : from_client) {
        const auto decoded = decode_client_message(encode_client_message(message));
        ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
        EXPECT_EQ(*decoded, message);
    }
    const std::vector<ServerMessage> from_server{
        Welcome{.nonce = 7, .client_id = 3, .tick = 100},
        State{.tick = 101, .input_tick = 99, .inputs_received = 12},
        Goodbye{.reason = GoodbyeReason::Replaced},
    };
    for (const ServerMessage& message : from_server) {
        const auto decoded = decode_server_message(encode_server_message(message));
        ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
        // A state's lists have no equality: the same bytes again is the same message.
        EXPECT_EQ(encode_server_message(*decoded), encode_server_message(message));
    }
}

TEST(Messages, DamagedBytesAreErrorsNeverCrashes) {
    const std::vector<std::uint8_t> good =
        encode_client_message(Input{.tick = 9, .newest = 1, .entries = {entry(1, 9)}});
    for (std::size_t length = 0; length < good.size(); ++length) {
        EXPECT_FALSE(decode_client_message(std::span(good).first(length)).has_value()) << length;
    }
    std::vector<std::uint8_t> longer = good;
    longer.push_back(1);
    EXPECT_FALSE(decode_client_message(longer).has_value()) << "bytes left over";
    std::vector<std::uint8_t> other = good;
    other.front() = 13;
    ASSERT_FALSE(decode_client_message(other).has_value());
    EXPECT_EQ(decode_client_message(other).error().code, engine_net::WireErrorCode::VersionMismatch);
    other = good;
    other[1] = 99;
    EXPECT_FALSE(decode_client_message(other).has_value()) << "unknown tag";
    EXPECT_FALSE(decode_server_message(std::vector<std::uint8_t>{}).has_value());
}

}  // namespace
}  // namespace retreat::engine_netcore
