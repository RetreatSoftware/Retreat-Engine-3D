// Smaller numbers on the wire (port of net/quantize.rs): a body's position, rotation and velocities travel as
// integers of a fixed step. Every step rounds to at most a quarter of its comparison tolerance (state_delta.hpp), so
// a prediction that matched the exact value still matches the quantized one:
// - position 1/4096 m; linear and angular velocity 1/1024 per second;
// - rotation "smallest three" (the largest component of the unit quaternion is left out and rebuilt, the other three
//   lie in +-1/sqrt(2)) at 16 bits each; the identity rotation is one byte.
// The server and every predicting client also snap replicated poses to these steps after each tick
// (replicated.hpp), so both hold exactly the pose the wire carries. Bit for bit the Rust build's values
// (migration/reference/values/quantization.json).
#pragma once

#include <array>
#include <cstdint>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/byte_io.hpp"

namespace retreat::engine_netcore {

inline constexpr float position_step = 1.0F / 4096.0F;
inline constexpr float velocity_step = 1.0F / 1024.0F;

using WireVec3 = std::array<std::int32_t, 3>;

// Each number to the nearest step; non-finite numbers become 0, numbers out of range saturate.
[[nodiscard]] WireVec3 quantize_vec3(coresdk_math::Vec3 value, float step);
[[nodiscard]] coresdk_math::Vec3 dequantize_vec3(const WireVec3& units, float step);

struct WireRotation {
    static constexpr std::uint8_t identity = 0;
    // `identity`, or 1..4: which component (x, y, z, w) was left out. The left-out one is positive.
    std::uint8_t tag = identity;
    std::array<std::int16_t, 3> rest{};  // the other three in order, +-32767 over +-1/sqrt(2)

    bool operator==(const WireRotation&) const = default;
};

// A rotation of no length or with non-finite parts is the identity.
[[nodiscard]] WireRotation quantize_rotation(coresdk_math::Quat rotation);
[[nodiscard]] coresdk_math::Quat dequantize_rotation(const WireRotation& rotation);

void write_wire_vec3(engine_api::ByteWriter& writer, const WireVec3& units);
[[nodiscard]] WireVec3 read_wire_vec3(engine_api::ByteReader& reader, std::string_view field);
void write_wire_rotation(engine_api::ByteWriter& writer, const WireRotation& rotation);
[[nodiscard]] WireRotation read_wire_rotation(engine_api::ByteReader& reader);

}  // namespace retreat::engine_netcore
