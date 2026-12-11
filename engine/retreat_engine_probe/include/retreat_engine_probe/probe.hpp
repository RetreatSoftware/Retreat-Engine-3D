// Toolchain probe: small functions whose results show that the compiler, the standard library and the
// float rules are what CLAUDE.md "C++ toolchain" says, natively and in wasm32.
#pragma once

#include <cstdint>
#include <expected>
#include <span>

namespace retreat::engine_probe {

enum class ProbeError : std::uint8_t { EmptyInput };

// The mean of `values`, or EmptyInput. Exercises std::expected and std::span.
[[nodiscard]] std::expected<float, ProbeError> mean(std::span<const float> values);

// a * b + c in one expression: the product is rounded before the sum unless the compiler fused them.
[[nodiscard]] float multiply_then_add(float a, float b, float c);

// A hash over the bits of a fixed chain of IEEE-exact operations (+ - * / sqrt, int and float
// conversions). Every target and optimization level must give the same value.
[[nodiscard]] std::uint64_t float_fingerprint(std::uint32_t steps);

// A string literal in the library, for the check that our objects do not pool literals (`/GF-`).
[[nodiscard]] const char* probe_name();

}  // namespace retreat::engine_probe
