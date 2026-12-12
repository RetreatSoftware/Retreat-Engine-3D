// FNV-1a 64, written out so recorded hashes never change (the same function as the Rust `state.hash`).
// Values are fed byte by byte in little-endian order, so no padding, pointer or size_t ever enters a hash.
#pragma once

#include <bit>
#include <cstdint>
#include <string_view>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"

namespace retreat::engine_physics {

class Fnv1a64 {
public:
    void byte(std::uint8_t value) {
        hash_ = (hash_ ^ value) * 0x00000100000001b3ULL;
    }
    // The text's bytes and a closing 0, so "ab" + "c" and "a" + "bc" differ.
    void text(std::string_view value) {
        for (const char c : value) {
            byte(static_cast<std::uint8_t>(c));
        }
        byte(0);
    }
    void word(std::uint32_t value) {
        for (std::uint32_t shift = 0; shift < 32; shift += 8) {
            byte(static_cast<std::uint8_t>(value >> shift));
        }
    }
    void real(float value) {
        word(std::bit_cast<std::uint32_t>(value));
    }
    void vec(coresdk_math::Vec3 v) {
        real(v.x);
        real(v.y);
        real(v.z);
    }
    void quat(coresdk_math::Quat q) {
        real(q.x);
        real(q.y);
        real(q.z);
        real(q.w);
    }
    [[nodiscard]] std::uint64_t value() const {
        return hash_;
    }

private:
    std::uint64_t hash_ = 0xcbf29ce484222325ULL;
};

}  // namespace retreat::engine_physics
