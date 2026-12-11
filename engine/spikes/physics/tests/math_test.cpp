#include "retreat_engine_physics_spike/math.hpp"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstdint>

namespace {

using namespace retreat::physics;

TEST(PhysicsMath, TrigIsCloseToTheLibrary) {
    for (int i = -2000; i <= 2000; ++i) {
        const float angle = static_cast<float>(i) * 0.01F;
        EXPECT_NEAR(sine(angle), std::sin(angle), 2e-6F) << angle;
        EXPECT_NEAR(cosine(angle), std::cos(angle), 2e-6F) << angle;
        const float y = std::sin(angle);
        const float x = std::cos(angle) * 0.7F;
        EXPECT_NEAR(arctangent2(y, x), std::atan2(y, x), 1e-5F) << angle;
    }
}

// The same bits on every preset: any difference between native and wasm changes this number.
TEST(PhysicsMath, TrigBitsAreTheSameOnEveryTarget) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    const volatile float step = 0.0137F;
    float angle = -30.0F;
    for (int i = 0; i < 5000; ++i) {
        angle += step;
        for (const float value : {sine(angle), cosine(angle), arctangent2(angle, 1.5F - angle)}) {
            hash = (hash ^ std::bit_cast<std::uint32_t>(value)) * 0x00000100000001b3ULL;
        }
    }
    EXPECT_EQ(hash, 2975347625666876843ULL);
}

}  // namespace
