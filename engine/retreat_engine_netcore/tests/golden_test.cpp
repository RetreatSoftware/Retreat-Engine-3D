// The wire quantization and the interest grid against the frozen Rust build's values
// (migration/reference/values/quantization.json and interest.json), bit for bit.
#include <gtest/gtest.h>

#include <bit>
#include <cstdint>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "retreat_engine_netcore/interest_grid.hpp"
#include "retreat_engine_netcore/quantize.hpp"
#include "retreat_engine_netcore/tick_pacing.hpp"

namespace retreat::engine_netcore::testing {
namespace {

using nlohmann::json;

json golden(const char* path) {
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.is_open()) << path;
    return json::parse(file);
}

float from_bits(const json& text) {
    return std::bit_cast<float>(static_cast<std::uint32_t>(std::stoul(text.get<std::string>(), nullptr, 16)));
}

std::uint32_t bits(float value) {
    return std::bit_cast<std::uint32_t>(value);
}

TEST(Golden, QuantizedVectorsAreTheRustBuilds) {
    const json file = golden(RETREAT_QUANTIZATION_GOLDEN);
    EXPECT_EQ(file["position_step"].get<double>(), static_cast<double>(position_step));
    EXPECT_EQ(file["velocity_step"].get<double>(), static_cast<double>(velocity_step));
    ASSERT_FALSE(file["vectors"].empty());
    for (const json& one : file["vectors"]) {
        const float step = one["kind"] == "position" ? position_step : velocity_step;
        const json& in = one["in_bits"];
        const WireVec3 units = quantize_vec3({from_bits(in[0]), from_bits(in[1]), from_bits(in[2])}, step);
        EXPECT_EQ(units, one["units"].get<WireVec3>()) << one.dump();
        const coresdk_math::Vec3 out = dequantize_vec3(units, step);
        EXPECT_EQ(bits(out.x), bits(from_bits(one["out_bits"][0]))) << one.dump();
        EXPECT_EQ(bits(out.y), bits(from_bits(one["out_bits"][1]))) << one.dump();
        EXPECT_EQ(bits(out.z), bits(from_bits(one["out_bits"][2]))) << one.dump();
    }
}

TEST(Golden, QuantizedRotationsAreTheRustBuilds) {
    const json file = golden(RETREAT_QUANTIZATION_GOLDEN);
    ASSERT_FALSE(file["rotations"].empty());
    for (const json& one : file["rotations"]) {
        const json& in = one["in_bits_xyzw"];
        const WireRotation wire =
            quantize_rotation({from_bits(in[0]), from_bits(in[1]), from_bits(in[2]), from_bits(in[3])});
        WireRotation expected;
        if (one["wire"].is_object()) {
            expected.tag = static_cast<std::uint8_t>(one["wire"]["largest"].get<int>() + 1);
            expected.rest = one["wire"]["rest"].get<std::array<std::int16_t, 3>>();
        }
        EXPECT_EQ(wire, expected) << one.dump();
        const coresdk_math::Quat out = dequantize_rotation(wire);
        const std::array<float, 4> parts{out.x, out.y, out.z, out.w};
        for (std::size_t index = 0; index < parts.size(); ++index) {
            EXPECT_EQ(bits(parts[index]), bits(from_bits(one["out_bits_xyzw"][index]))) << one.dump();
        }
    }
}

TEST(Golden, TickPacingIsTheRustBuilds) {
    const json file = golden(RETREAT_TICK_PACING_GOLDEN);
    ASSERT_FALSE(file["drain_time_scale"].empty());
    for (const json& one : file["drain_time_scale"]) {
        const float scale = drain_time_scale(one["slack"].get<std::int64_t>(), one["goal"].get<std::int64_t>());
        EXPECT_EQ(bits(scale), bits(from_bits(one["time_scale_bits"]))) << one.dump();
    }
    ASSERT_FALSE(file["client_pacing"].empty());
    for (const json& sequence : file["client_pacing"]) {
        ClientPacing pacing;
        for (const json& step : sequence["steps"]) {
            const auto tick = step["oldest_tick"].get<std::uint64_t>();
            pacing.on_report({.slack = step["slack"].get<std::int64_t>(), .oldest_tick = tick});
            EXPECT_EQ(pacing.time_scale(), step["time_scale"].get<float>()) << step.dump();
            EXPECT_EQ(pacing.catch_up(), step["catch_up"].get<std::uint64_t>()) << step.dump();
            EXPECT_EQ(pacing.jump(), step["jump"].get<std::uint64_t>()) << step.dump();
            if (step["then_adjusted"].get<bool>()) {
                pacing.adjusted(tick);
            }
        }
    }
    std::uint64_t spread_end = 0;
    for (const json& one : file["schedule_input"]) {
        ASSERT_EQ(spread_end, one["spread_end_before"].get<std::uint64_t>()) << one.dump();
        EXPECT_EQ(schedule_input(one["next"].get<std::uint64_t>(), one["tick"].get<std::uint64_t>(), spread_end),
                  one["slot"].get<std::uint64_t>())
            << one.dump();
        EXPECT_EQ(spread_end, one["spread_end_after"].get<std::uint64_t>()) << one.dump();
    }
}

engine_api::ZonePosition place(const json& value, const std::vector<std::string>& zones) {
    const std::string name = value[0].get<std::string>();
    const auto zone = std::ranges::find(zones, name);
    const json& at = value[1];
    return {.zone = *zone, .position = {at[0].get<float>(), at[1].get<float>(), at[2].get<float>()}};
}

TEST(Golden, InterestAudiencesAreTheRustBuilds) {
    const json file = golden(RETREAT_INTEREST_GOLDEN);
    const std::vector<std::string> zones{"town", "mine"};
    ASSERT_FALSE(file.empty());
    for (const json& one : file) {
        std::vector<InterestEntity> entities;
        for (const json& source : one["entities"]) {
            InterestEntity entity;
            if (!source["private"].is_null()) {
                entity.private_to = source["private"].get<std::uint32_t>();
            }
            if (!source["zoned"].is_null()) {
                entity.zoned =
                    ZonedPlace{.at = place(source["zoned"], zones), .zone_wide = source["zoned"][2].get<bool>()};
            }
            entities.push_back(entity);
        }
        const std::optional<float> radius =
            one["radius"].is_null() ? std::nullopt : std::optional<float>(one["radius"].get<float>());
        const InterestGrid grid(entities, radius);
        for (const json& query : one["queries"]) {
            std::optional<engine_api::ZonePosition> viewer;
            if (!query["viewer"].is_null()) {
                viewer = place(query["viewer"], zones);
            }
            const InterestAudience audience = grid.audience(query["client"].get<std::uint32_t>(), viewer,
                                                            [](std::size_t index) { return index % 4 == 0; });
            std::string visible;
            for (const bool seen : audience.visible) {
                visible += seen ? '1' : '0';
            }
            EXPECT_EQ(visible, query["visible"].get<std::string>()) << one["case"] << " " << query.dump();
            EXPECT_EQ(audience.zoned_visible, query["zoned_visible"].get<std::vector<std::size_t>>()) << one["case"];
        }
    }
}

}  // namespace
}  // namespace retreat::engine_netcore::testing
