// Explicit binary encoding, for network messages (retreat_engine_net adds the version byte: wire.hpp) and for
// replicated components (net_state.hpp): fields in a fixed order, each written explicitly (never `sizeof` or a
// struct's memory image; wasm32 is 32-bit). Integers wider than a byte are LEB128 varints (signed ones zigzag
// first), f32 is its IEEE bits little-endian, strings and byte runs are a varint length and the bytes.
//
// Reading damaged, truncated or empty bytes gives a WireError, never a crash: ByteReader keeps the first failure,
// returns zero values after it, and `finish()` reports it. Check `ok()` before acting on values.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace retreat::engine_api {

enum class WireErrorCode : std::uint8_t { Empty, VersionMismatch, Damaged };

struct WireError {
    WireErrorCode code = WireErrorCode::Damaged;
    std::string message;
};

class ByteWriter {
public:
    // Room for a typical message part up front: growing byte by byte cost several allocations an item.
    ByteWriter() {
        bytes_.reserve(64);
    }
    // Empties the writer and keeps its room, so one writer can measure or hash many items.
    void clear() {
        bytes_.clear();
    }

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

    // Reads the version byte: Empty when there is nothing, VersionMismatch when it is not `expected`.
    void read_version(std::uint8_t expected);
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

}  // namespace retreat::engine_api
