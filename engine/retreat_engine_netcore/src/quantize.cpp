#include "retreat_engine_netcore/quantize.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace retreat::engine_netcore {
namespace {

// 32767 * sqrt(2) as f32, the Rust constant.
constexpr float rotation_scale = 32767.0F * std::numbers::sqrt2_v<float>;
constexpr float max_component = 32767.0F;
constexpr float two_to_31 = 2147483648.0F;

std::int32_t to_units(float value, float step) {
    if (!std::isfinite(value)) {
        return 0;
    }
    const float units = std::round(value / step);
    if (units >= two_to_31) {
        return std::numeric_limits<std::int32_t>::max();
    }
    if (units <= -two_to_31) {
        return std::numeric_limits<std::int32_t>::min();
    }
    return static_cast<std::int32_t>(units);
}

float from_units(std::int32_t units, float step) {
    return static_cast<float>(units) * step;
}

// Summed left to right and normalized by the reciprocal: the one order that reproduces the Rust build's bits
// (quantization.json).
float length_squared(const std::array<float, 4>& q) {
    return (q[0] * q[0]) + (q[1] * q[1]) + (q[2] * q[2]) + (q[3] * q[3]);
}

std::array<float, 4> normalized(const std::array<float, 4>& q) {
    const float inverse = 1.0F / std::sqrt(length_squared(q));
    return {q[0] * inverse, q[1] * inverse, q[2] * inverse, q[3] * inverse};
}

}  // namespace

WireVec3 quantize_vec3(coresdk_math::Vec3 value, float step) {
    return {to_units(value.x, step), to_units(value.y, step), to_units(value.z, step)};
}

coresdk_math::Vec3 dequantize_vec3(const WireVec3& units, float step) {
    return {from_units(units[0], step), from_units(units[1], step), from_units(units[2], step)};
}

WireRotation quantize_rotation(coresdk_math::Quat rotation) {
    std::array<float, 4> components{rotation.x, rotation.y, rotation.z, rotation.w};
    const bool finite = std::ranges::all_of(components, [](float value) { return std::isfinite(value); });
    if (!finite || !(length_squared(components) > 0.0F)) {
        return {};
    }
    components = normalized(components);
    // The last of equally large components, as Rust's max_by.
    std::size_t largest = 0;
    for (std::size_t index = 1; index < components.size(); ++index) {
        if (std::fabs(components[index]) >= std::fabs(components[largest])) {
            largest = index;
        }
    }
    // q and -q are the same rotation: make the left-out component positive.
    const float sign = components[largest] < 0.0F ? -1.0F : 1.0F;
    WireRotation wire{.tag = static_cast<std::uint8_t>(largest + 1), .rest = {}};
    std::size_t slot = 0;
    for (std::size_t index = 0; index < components.size(); ++index) {
        if (index != largest) {
            const float scaled = std::round(components[index] * sign * rotation_scale);
            wire.rest[slot++] = static_cast<std::int16_t>(std::clamp(scaled, -max_component, max_component));
        }
    }
    if (largest == 3 && wire.rest == std::array<std::int16_t, 3>{}) {
        return {};
    }
    return wire;
}

coresdk_math::Quat dequantize_rotation(const WireRotation& rotation) {
    if (rotation.tag == WireRotation::identity) {
        return {0.0F, 0.0F, 0.0F, 1.0F};
    }
    const std::size_t largest = std::min<std::size_t>(rotation.tag - 1U, 3U);
    std::array<float, 4> components{};
    std::size_t slot = 0;
    float sum = 0.0F;
    for (std::size_t index = 0; index < components.size(); ++index) {
        if (index != largest) {
            components[index] = static_cast<float>(rotation.rest[slot++]) / rotation_scale;
            sum += components[index] * components[index];
        }
    }
    const float left = 1.0F - sum;
    components[largest] = std::sqrt(left > 0.0F ? left : 0.0F);
    components = normalized(components);
    return {components[0], components[1], components[2], components[3]};
}

void write_wire_vec3(engine_api::ByteWriter& writer, const WireVec3& units) {
    for (const std::int32_t unit : units) {
        writer.write_i32(unit);
    }
}

WireVec3 read_wire_vec3(engine_api::ByteReader& reader, std::string_view field) {
    WireVec3 units{};
    for (std::int32_t& unit : units) {
        unit = reader.read_i32(field);
    }
    return units;
}

void write_wire_rotation(engine_api::ByteWriter& writer, const WireRotation& rotation) {
    writer.write_u8(rotation.tag);
    if (rotation.tag != WireRotation::identity) {
        for (const std::int16_t component : rotation.rest) {
            writer.write_i32(component);
        }
    }
}

WireRotation read_wire_rotation(engine_api::ByteReader& reader) {
    WireRotation rotation;
    rotation.tag = reader.read_u8("body.rotation");
    if (rotation.tag > 4) {
        reader.fail("body.rotation", "is not a known rotation form");
        return {};
    }
    if (rotation.tag != WireRotation::identity) {
        for (std::int16_t& component : rotation.rest) {
            const std::int32_t value = reader.read_i32("body.rotation");
            if (value < -32767 || value > 32767) {
                reader.fail("body.rotation", "out of range");
                return {};
            }
            component = static_cast<std::int16_t>(value);
        }
    }
    return rotation;
}

}  // namespace retreat::engine_netcore
