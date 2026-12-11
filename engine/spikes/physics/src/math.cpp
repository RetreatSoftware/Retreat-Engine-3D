#include "retreat_engine_physics_spike/math.hpp"

#include <cstdint>
#include <numbers>

namespace retreat::physics {
namespace {

constexpr float pi = std::numbers::pi_v<float>;
constexpr float half_pi = 1.57079632679490F;
// pi/2 split in two so that angle - k*pi/2 keeps its precision (Cody-Waite).
constexpr float half_pi_high = 1.5707963F;
constexpr float half_pi_low = -4.3711388e-8F;

// Taylor series on [-pi/4, pi/4]; the truncation error is below 1e-7 there.
float sine_kernel(float r) {
    const float r2 = r * r;
    return r +
           (r * r2 * (-1.0F / 6.0F + (r2 * (1.0F / 120.0F + (r2 * (-1.0F / 5040.0F + (r2 * (1.0F / 362880.0F))))))));
}
float cosine_kernel(float r) {
    const float r2 = r * r;
    return 1.0F + (r2 * (-0.5F + (r2 * (1.0F / 24.0F + (r2 * (-1.0F / 720.0F + (r2 * (1.0F / 40320.0F))))))));
}

// sin(angle + shift * pi/2).
float sine_shifted(float angle, std::int32_t shift) {
    const float scaled = angle * (1.0F / half_pi);
    // Nearest integer; clamped first, because float-to-int out of range differs by target.
    const float limited = clamp(scaled, -1.0e6F, 1.0e6F);
    const auto k = static_cast<std::int32_t>(limited + (limited >= 0.0F ? 0.5F : -0.5F));
    const auto kf = static_cast<float>(k);
    const float r = (angle - (kf * half_pi_high)) - (kf * half_pi_low);
    switch (static_cast<std::uint32_t>(k + shift) & 3U) {
        case 0U:
            return sine_kernel(r);
        case 1U:
            return cosine_kernel(r);
        case 2U:
            return -sine_kernel(r);
        default:
            return -cosine_kernel(r);
    }
}

// atan on [0, 1].
float arctangent_unit(float t) {
    // atan(t) = pi/8 + atan((t - tan(pi/8)) / (1 + t tan(pi/8))) keeps the series argument small.
    constexpr float tan_pi_8 = 0.41421356237F;
    const float u = (t - tan_pi_8) / (1.0F + (t * tan_pi_8));
    const float u2 = u * u;
    float sum = 1.0F / 13.0F;
    sum = (-1.0F / 11.0F) + (u2 * sum);
    sum = (1.0F / 9.0F) + (u2 * sum);
    sum = (-1.0F / 7.0F) + (u2 * sum);
    sum = (1.0F / 5.0F) + (u2 * sum);
    sum = (-1.0F / 3.0F) + (u2 * sum);
    sum = 1.0F + (u2 * sum);
    return (pi / 8.0F) + (u * sum);
}

}  // namespace

float sine(float angle) {
    return sine_shifted(angle, 0);
}

float cosine(float angle) {
    return sine_shifted(angle, 1);
}

float arctangent2(float y, float x) {
    const float ax = std::fabs(x);
    const float ay = std::fabs(y);
    if (ax == 0.0F && ay == 0.0F) {
        return 0.0F;
    }
    float angle = ax >= ay ? arctangent_unit(ay / ax) : half_pi - arctangent_unit(ax / ay);
    if (x < 0.0F) {
        angle = pi - angle;
    }
    return y < 0.0F ? -angle : angle;
}

}  // namespace retreat::physics
