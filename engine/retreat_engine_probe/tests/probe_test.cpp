#include "retreat_engine_probe/probe.hpp"

#include <gtest/gtest.h>

#include <array>

namespace {

using retreat::engine_probe::float_fingerprint;
using retreat::engine_probe::mean;
using retreat::engine_probe::multiply_then_add;
using retreat::engine_probe::ProbeError;

TEST(EngineProbe, MeanOfValues) {
    const std::array values{1.0F, 2.0F, 6.0F};
    EXPECT_EQ(mean(values), 3.0F);
}

TEST(EngineProbe, MeanOfNothingIsAnError) {
    const auto result = mean({});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ProbeError::EmptyInput);
}

// (1 + 2^-12)^2 = 1 + 2^-11 + 2^-24; the 2^-24 is lost when the product is rounded to float on its
// own, and survives only if the compiler fuses the multiply and the add.
TEST(EngineProbe, MultiplyAddIsNotFused) {
    const volatile float a = 1.0F + 0x1p-12F;
    const volatile float c = -(1.0F + 0x1p-11F);
    EXPECT_EQ(multiply_then_add(a, a, c), 0.0F);
}

TEST(EngineProbe, FloatResultsAreTheSameOnEveryTarget) {
    const volatile std::uint32_t steps = 10000;
    EXPECT_EQ(float_fingerprint(steps), 17670046083872575593ULL);
}

}  // namespace
