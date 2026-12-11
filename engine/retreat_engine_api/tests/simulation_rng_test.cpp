// Port of simulation_rng.rs tests, and the golden derived streams of
// migration/reference/values/derived_streams.json (captured from the frozen Rust build).
#include "retreat_engine_api/simulation_rng.hpp"

#include <gtest/gtest.h>

#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>

namespace retreat::engine_api {
namespace {

TEST(SimulationSeed, a_stream_is_the_same_for_the_same_seed_stream_and_key_and_differs_otherwise) {
    const std::uint64_t first = SimulationSeed{7}.stream("monsters.drop", "east_rat/1").next_u64();
    EXPECT_EQ(first, SimulationSeed{7}.stream("monsters.drop", "east_rat/1").next_u64());
    EXPECT_NE(first, SimulationSeed{8}.stream("monsters.drop", "east_rat/1").next_u64());
    EXPECT_NE(first, SimulationSeed{7}.stream("monsters.drops", "east_rat/1").next_u64());
    EXPECT_NE(first, SimulationSeed{7}.stream("monsters.drop", "east_rat/2").next_u64());
    // The length prefix keeps a stream id from colliding with a key that contains it.
    EXPECT_NE(first, SimulationSeed{7}.stream("monsters.dro", "pseast_rat/1").next_u64());
}

TEST(SimulationRng, the_shared_rng_is_the_coresdk_generator_of_the_seed) {
    SimulationRng rng = SimulationRng::from_seed(42);
    auto plain = coresdk_rng::RetreatRng::from_seed(42);
    EXPECT_EQ(rng.rng.next_u64(), plain.next_u64());
    SimulationRng copy = rng;  // rollback copies it
    EXPECT_EQ(copy, rng);
    EXPECT_EQ(copy.rng.next_u64(), rng.rng.next_u64());
}

std::string hex16(std::uint64_t value) {
    std::array<char, 17> text{};
    std::snprintf(text.data(), text.size(), "%016llx", static_cast<unsigned long long>(value));
    return text.data();
}

TEST(SimulationSeed, every_reference_stream_matches_the_rust_build_bit_for_bit) {
    std::ifstream file(RETREAT_DERIVED_STREAMS_GOLDEN);
    ASSERT_TRUE(file.good()) << "golden file missing: " << RETREAT_DERIVED_STREAMS_GOLDEN;
    const auto golden = nlohmann::json::parse(file);
    ASSERT_GE(golden.size(), 20U);
    for (const auto& entry : golden) {
        const std::string seed_text = entry["seed"];
        std::uint64_t seed = 0;
        ASSERT_EQ(std::from_chars(seed_text.data(), seed_text.data() + seed_text.size(), seed).ec, std::errc{});
        auto rng = SimulationSeed{seed}.stream(entry["stream"].get<std::string>(), entry["key"].get<std::string>());
        std::vector<std::string> actual;
        actual.reserve(4);
        for (int index = 0; index < 4; ++index) {
            actual.push_back(hex16(rng.next_u64()));
        }
        EXPECT_EQ(actual, entry["first_u64_hex"].get<std::vector<std::string>>())
            << "seed " << seed_text << " stream `" << entry["stream"].get<std::string>() << "` key `"
            << entry["key"].get<std::string>() << "`";
    }
}

}  // namespace
}  // namespace retreat::engine_api
