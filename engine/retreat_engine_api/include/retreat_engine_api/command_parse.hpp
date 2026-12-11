// Reading one command argument as a typed value. The error reasons are the texts of Rust's `FromStr` errors, so a
// message is the same in both builds (migration/reference/values/command_errors.json).
//
// Supported types: float, double, bool, std::string and the fixed-width integers (std::int8_t .. std::uint64_t).
// Floats accept what Rust accepts (`+2`, `.5`, `5.`, `1e3`, `nan`, `inf`, `-infinity`, any case; an overflow is
// infinity, an underflow zero) and reject `0x10`, `1,5`, `--1`. Integers accept an optional `+` (and `-` for signed).
#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace retreat::engine_api {

// The reason text on failure (`invalid digit found in string`), not a full message.
template <class T>
[[nodiscard]] std::expected<T, std::string> parse_command_value(std::string_view text) = delete;

template <>
[[nodiscard]] std::expected<float, std::string> parse_command_value<float>(std::string_view text);
template <>
[[nodiscard]] std::expected<double, std::string> parse_command_value<double>(std::string_view text);
template <>
[[nodiscard]] std::expected<bool, std::string> parse_command_value<bool>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::string, std::string> parse_command_value<std::string>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::int8_t, std::string> parse_command_value<std::int8_t>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::int16_t, std::string> parse_command_value<std::int16_t>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::int32_t, std::string> parse_command_value<std::int32_t>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::int64_t, std::string> parse_command_value<std::int64_t>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::uint8_t, std::string> parse_command_value<std::uint8_t>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::uint16_t, std::string> parse_command_value<std::uint16_t>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::uint32_t, std::string> parse_command_value<std::uint32_t>(std::string_view text);
template <>
[[nodiscard]] std::expected<std::uint64_t, std::string> parse_command_value<std::uint64_t>(std::string_view text);

}  // namespace retreat::engine_api
