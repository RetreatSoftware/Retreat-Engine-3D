#include "retreat_engine_net/wire.hpp"

#include <bit>
#include <format>
#include <limits>
#include <utility>

namespace retreat::engine_net {

namespace {

// The length in bytes of the UTF-8 sequence starting at `bytes[0]`, or 0 when it is not valid UTF-8 (overlong
// forms, surrogates and values above U+10FFFF included).
std::size_t utf8_length(std::span<const std::uint8_t> bytes) {
    const std::uint8_t first = bytes[0];
    if (first < 0x80) {
        return 1;
    }
    std::size_t length = 0;
    std::uint8_t lowest = 0x80;
    std::uint8_t highest = 0xBF;
    if (first >= 0xC2 && first <= 0xDF) {
        length = 2;
    } else if (first >= 0xE0 && first <= 0xEF) {
        length = 3;
        lowest = first == 0xE0 ? 0xA0 : 0x80;
        highest = first == 0xED ? 0x9F : 0xBF;
    } else if (first >= 0xF0 && first <= 0xF4) {
        length = 4;
        lowest = first == 0xF0 ? 0x90 : 0x80;
        highest = first == 0xF4 ? 0x8F : 0xBF;
    } else {
        return 0;
    }
    if (bytes.size() < length || bytes[1] < lowest || bytes[1] > highest) {
        return 0;
    }
    for (std::size_t index = 2; index < length; ++index) {
        if (bytes[index] < 0x80 || bytes[index] > 0xBF) {
            return 0;
        }
    }
    return length;
}

bool is_utf8(std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        const std::size_t length = utf8_length(bytes);
        if (length == 0) {
            return false;
        }
        bytes = bytes.subspan(length);
    }
    return true;
}

}  // namespace

void ByteWriter::write_u8(std::uint8_t value) {
    bytes_.push_back(value);
}

void ByteWriter::write_bool(bool value) {
    bytes_.push_back(value ? 1 : 0);
}

void ByteWriter::write_u32(std::uint32_t value) {
    write_u64(value);
}

void ByteWriter::write_u64(std::uint64_t value) {
    while (value >= 0x80) {
        bytes_.push_back(static_cast<std::uint8_t>(value | 0x80));
        value >>= 7;
    }
    bytes_.push_back(static_cast<std::uint8_t>(value));
}

void ByteWriter::write_i32(std::int32_t value) {
    write_i64(value);
}

void ByteWriter::write_i64(std::int64_t value) {
    const auto bits = static_cast<std::uint64_t>(value);
    write_u64((bits << 1) ^ (value < 0 ? ~std::uint64_t{0} : 0));
}

void ByteWriter::write_f32(float value) {
    const auto bits = std::bit_cast<std::uint32_t>(value);
    for (int shift = 0; shift < 32; shift += 8) {
        bytes_.push_back(static_cast<std::uint8_t>(bits >> shift));
    }
}

void ByteWriter::write_bytes(std::span<const std::uint8_t> value) {
    write_u64(value.size());
    bytes_.insert(bytes_.end(), value.begin(), value.end());
}

void ByteWriter::write_string(std::string_view value) {
    write_u64(value.size());
    for (const char character : value) {
        bytes_.push_back(static_cast<std::uint8_t>(character));
    }
}

std::vector<std::uint8_t> ByteWriter::take() {
    return std::exchange(bytes_, {});
}

void write_header(ByteWriter& writer) {
    writer.write_u8(wire_version);
}

void ByteReader::fail_with(WireErrorCode code, std::string message) {
    if (!failed_) {
        failed_ = true;
        error_ = WireError{.code = code, .message = std::move(message)};
        position_ = bytes_.size();
    }
}

void ByteReader::fail(std::string_view field, std::string_view reason) {
    fail_with(WireErrorCode::Damaged, std::format("network message is damaged or truncated: field `{}` at byte {}: {}",
                                                  field, position_, reason));
}

void ByteReader::read_header() {
    if (bytes_.empty()) {
        fail_with(WireErrorCode::Empty, "empty network message (no version byte)");
        return;
    }
    const std::uint8_t found = read_u8("version");
    if (found != wire_version) {
        fail_with(WireErrorCode::VersionMismatch,
                  std::format("network message has wire version {}, but this build speaks {}; update the older side",
                              found, wire_version));
    }
}

std::uint8_t ByteReader::read_u8(std::string_view field) {
    if (position_ >= bytes_.size()) {
        fail(field, "the message ends here");
        return 0;
    }
    return bytes_[position_++];
}

bool ByteReader::read_bool(std::string_view field) {
    const std::uint8_t value = read_u8(field);
    if (value > 1) {
        fail(field, "a bool must be 0 or 1");
        return false;
    }
    return value == 1;
}

std::uint64_t ByteReader::read_varint(std::string_view field, int bits) {
    std::uint64_t value = 0;
    for (int shift = 0; shift < bits; shift += 7) {
        const std::uint8_t byte = read_u8(field);
        const std::uint64_t part = byte & 0x7FU;
        // The last byte of the widest number may only use the bits that are left.
        if (bits - shift < 7 && (part >> (bits - shift)) != 0) {
            break;
        }
        value |= part << shift;
        if ((byte & 0x80U) == 0) {
            // One number has one encoding: a trailing zero byte is refused.
            if (byte == 0 && shift > 0) {
                break;
            }
            return failed_ ? 0 : value;
        }
    }
    fail(field, "not a valid variable-length number");
    return 0;
}

std::uint32_t ByteReader::read_u32(std::string_view field) {
    return static_cast<std::uint32_t>(read_varint(field, 32));
}

std::uint64_t ByteReader::read_u64(std::string_view field) {
    return read_varint(field, 64);
}

std::int64_t ByteReader::read_i64(std::string_view field) {
    const std::uint64_t bits = read_varint(field, 64);
    return static_cast<std::int64_t>((bits >> 1) ^ (0 - (bits & 1U)));
}

std::int32_t ByteReader::read_i32(std::string_view field) {
    const std::int64_t value = read_i64(field);
    if (value < std::numeric_limits<std::int32_t>::min() || value > std::numeric_limits<std::int32_t>::max()) {
        fail(field, "out of the 32-bit range");
        return 0;
    }
    return static_cast<std::int32_t>(value);
}

float ByteReader::read_f32(std::string_view field) {
    std::uint32_t bits = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        bits |= std::uint32_t{read_u8(field)} << shift;
    }
    return failed_ ? 0.0F : std::bit_cast<float>(bits);
}

std::size_t ByteReader::read_count(std::string_view field, std::size_t max_count) {
    const std::uint64_t count = read_u64(field);
    if (count > max_count || count > remaining()) {
        fail(field, "the length is larger than the message or the limit allows");
        return 0;
    }
    return static_cast<std::size_t>(count);
}

std::span<const std::uint8_t> ByteReader::take_run(std::string_view field, std::size_t max_size) {
    const std::size_t size = read_count(field, max_size);
    if (failed_) {
        return {};
    }
    const auto run = bytes_.subspan(position_, size);
    position_ += size;
    return run;
}

std::vector<std::uint8_t> ByteReader::read_bytes(std::string_view field, std::size_t max_size) {
    const auto run = take_run(field, max_size);
    return {run.begin(), run.end()};
}

std::string ByteReader::read_string(std::string_view field, std::size_t max_size) {
    const auto run = take_run(field, max_size);
    if (!is_utf8(run)) {
        fail(field, "the text is not valid UTF-8");
        return {};
    }
    return {run.begin(), run.end()};
}

std::expected<void, WireError> ByteReader::finish() {
    if (!failed_ && remaining() != 0) {
        fail("end", "bytes are left over after the message");
    }
    if (failed_) {
        return std::unexpected(error_);
    }
    return {};
}

}  // namespace retreat::engine_net
