// Field types of replicated components (net_state.hpp): values nested inside a component.
#include "retreat_engine_api/net_state.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace retreat::engine_api {
namespace {

struct Entry {
    std::string name;
    std::optional<std::uint32_t> score;
    static void net_fields(auto& self, auto&& field) {
        field("name", self.name);
        field("score", self.score);
    }
    [[nodiscard]] bool operator==(const Entry&) const = default;
};

struct Board {
    std::vector<Entry> entries;
    std::vector<std::pair<std::string, std::uint32_t>> cooldowns;
    static constexpr NetStateInfo net{.id = "test.board"};
    static void net_fields(auto& self, auto&& field) {
        field("entries", self.entries);
        field("cooldowns", self.cooldowns);
    }
};

TEST(NetState, NestedStructsAndPairsRoundTrip) {
    EXPECT_EQ(Board::net.id, "test.board");
    Board board;
    board.entries = {Entry{.name = "a", .score = 3}, Entry{.name = "b", .score = std::nullopt}};
    board.cooldowns = {{"fire", 12}};
    const std::vector<std::uint8_t> bytes = encode_net_state(board);
    const std::optional<Board> back = decode_net_state<Board>(bytes);
    ASSERT_TRUE(back.has_value());
    const Board decoded = back.value_or(Board{});
    EXPECT_EQ(decoded.entries, board.entries);
    EXPECT_EQ(decoded.cooldowns, board.cooldowns);
}

TEST(NetState, ADamagedNestedValueIsRefused) {
    Board board;
    board.entries = {Entry{.name = "a", .score = 3}};
    std::vector<std::uint8_t> bytes = encode_net_state(board);
    bytes.pop_back();
    EXPECT_FALSE(decode_net_state<Board>(bytes).has_value());
}

}  // namespace
}  // namespace retreat::engine_api
