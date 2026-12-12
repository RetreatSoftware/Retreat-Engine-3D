// The binary wire format of network messages: one version byte, then the message's fields in a fixed order, each
// written explicitly (never `sizeof` or a struct's memory image; wasm32 is 32-bit). Integers wider than a byte are
// LEB128 varints (signed ones zigzag first), f32 is its IEEE bits little-endian, strings and byte runs are a
// varint length and the bytes. The message types themselves come with the server and client (tasks N2-N5).
//
// Reading damaged, truncated, empty or other-version bytes gives a WireError, never a crash: ByteReader keeps the
// first failure, returns zero values after it, and `finish()` reports it. Check `ok()` before acting on values.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace retreat::engine_net {

// The version of the wire format this build speaks; the first byte of every message. Bump it with any message type
// change. 14: the first C++ format (the Rust build ends at 13, so the two refuse each other). Never 0: a message
// of the single byte 0 is the transport's heartbeat.
inline constexpr std::uint8_t wire_version = 14;
static_assert(wire_version != 0);

enum class WireErrorCode : std::uint8_t { Empty, VersionMismatch, Damaged };

struct WireError {
    WireErrorCode code = WireErrorCode::Damaged;
    std::string message;
};

class ByteWriter {
public:
    void write_u8(std::uint8_t value);
    void write_bool(bool value);
    void write_u32(std::uint32_t value);
    void write_u64(std::uint64_t value);
    void write_i32(std::int32_t value);
    void write_i64(std::int64_t value);
    void write_f32(float value);
    void write_bytes(std::span<const std::uint8_t> value);
    void write_string(std::string_view value);

    // The bytes so far; the span points into this writer.
    [[nodiscard]] std::span<const std::uint8_t> bytes() const {
        return bytes_;
    }
    // Moves the bytes out and leaves the writer empty.
    [[nodiscard]] std::vector<std::uint8_t> take();

private:
    std::vector<std::uint8_t> bytes_;
};

// Every read names its field, so a failure says which one broke.
class ByteReader {
public:
    // `bytes` must outlive the reader.
    explicit ByteReader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    // Reads the version byte: Empty when there is nothing, VersionMismatch for another build's message.
    void read_header();
    [[nodiscard]] std::uint8_t read_u8(std::string_view field);
    [[nodiscard]] bool read_bool(std::string_view field);
    [[nodiscard]] std::uint32_t read_u32(std::string_view field);
    [[nodiscard]] std::uint64_t read_u64(std::string_view field);
    [[nodiscard]] std::int32_t read_i32(std::string_view field);
    [[nodiscard]] std::int64_t read_i64(std::string_view field);
    [[nodiscard]] float read_f32(std::string_view field);
    [[nodiscard]] std::vector<std::uint8_t> read_bytes(std::string_view field, std::size_t max_size);
    // Refuses invalid UTF-8 (a name from a client later goes into JSON, which may not hold it).
    [[nodiscard]] std::string read_string(std::string_view field, std::size_t max_size);
    // The length of a list: at most `max_count`, and at most the bytes left (each element takes at least one), so
    // a damaged count never makes a huge allocation or loop.
    [[nodiscard]] std::size_t read_count(std::string_view field, std::size_t max_count);

    // Records a failure of the caller's own check (an unknown tag, a value out of range).
    void fail(std::string_view field, std::string_view reason);

    [[nodiscard]] bool ok() const {
        return !failed_;
    }
    [[nodiscard]] std::size_t remaining() const {
        return bytes_.size() - position_;
    }
    // The first failure, or the failure "bytes left over".
    [[nodiscard]] std::expected<void, WireError> finish();

private:
    void fail_with(WireErrorCode code, std::string message);
    [[nodiscard]] std::uint64_t read_varint(std::string_view field, int bits);
    [[nodiscard]] std::span<const std::uint8_t> take_run(std::string_view field, std::size_t max_size);

    std::span<const std::uint8_t> bytes_;  // owned by the caller
    std::size_t position_ = 0;
    bool failed_ = false;
    WireError error_;
};

// Starts a message: the version byte.
void write_header(ByteWriter& writer);

}  // namespace retreat::engine_net
