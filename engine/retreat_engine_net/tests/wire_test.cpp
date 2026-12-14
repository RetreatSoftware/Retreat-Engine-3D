// Ported from the Rust `net/wire.rs` tests (version refused with both versions named, empty input, every truncation
// and garbage refused), for the field codec; the message round trips come with the message types (N2-N5).
#include "retreat_engine_net/wire.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "retreat_coresdk_rng/rng.hpp"

namespace {

using namespace retreat::engine_net;

struct Sample {
    std::uint8_t tag = 7;
    bool flag = true;
    std::uint32_t small = 300;
    std::uint64_t tick = std::numeric_limits<std::uint64_t>::max();
    std::int32_t negative = std::numeric_limits<std::int32_t>::min();
    std::int64_t wide = -5;
    float position = -1.5F;
    std::string name = "caixa_\xC3\xA7_1";
    std::vector<std::uint8_t> data = {1, 2, 3};
};

std::vector<std::uint8_t> encode(const Sample& sample) {
    ByteWriter writer;
    write_header(writer);
    writer.write_u8(sample.tag);
    writer.write_bool(sample.flag);
    writer.write_u32(sample.small);
    writer.write_u64(sample.tick);
    writer.write_i32(sample.negative);
    writer.write_i64(sample.wide);
    writer.write_f32(sample.position);
    writer.write_string(sample.name);
    writer.write_bytes(sample.data);
    return writer.take();
}

std::expected<Sample, WireError> decode(const std::vector<std::uint8_t>& bytes) {
    ByteReader reader(bytes);
    retreat::engine_net::read_header(reader);
    Sample sample;
    sample.tag = reader.read_u8("tag");
    sample.flag = reader.read_bool("flag");
    sample.small = reader.read_u32("small");
    sample.tick = reader.read_u64("tick");
    sample.negative = reader.read_i32("negative");
    sample.wide = reader.read_i64("wide");
    sample.position = reader.read_f32("position");
    sample.name = reader.read_string("name", 64);
    sample.data = reader.read_bytes("data", 64);
    if (const auto done = reader.finish(); !done) {
        return std::unexpected(done.error());
    }
    return sample;
}

TEST(Wire, FieldsRoundTripExactly) {
    const Sample sample;
    const auto back = decode(encode(sample));
    ASSERT_TRUE(back.has_value()) << back.error().message;
    EXPECT_EQ(back->tag, sample.tag);
    EXPECT_EQ(back->flag, sample.flag);
    EXPECT_EQ(back->small, sample.small);
    EXPECT_EQ(back->tick, sample.tick);
    EXPECT_EQ(back->negative, sample.negative);
    EXPECT_EQ(back->wide, sample.wide);
    EXPECT_EQ(back->position, sample.position);
    EXPECT_EQ(back->name, sample.name);
    EXPECT_EQ(back->data, sample.data);
}

TEST(Wire, TheEncodingIsFixed) {
    ByteWriter writer;
    write_header(writer);
    writer.write_u32(300);
    writer.write_i32(-2);
    writer.write_f32(1.0F);
    writer.write_string("ab");
    const std::vector<std::uint8_t> expected{16, 0xAC, 0x02, 0x03, 0x00, 0x00, 0x80, 0x3F, 2, 'a', 'b'};
    EXPECT_EQ(writer.take(), expected);
}

TEST(Wire, AnotherVersionIsRefusedWithBothVersionsNamed) {
    auto bytes = encode(Sample{});
    bytes[0] = wire_version + 1;
    const auto back = decode(bytes);
    ASSERT_FALSE(back.has_value());
    EXPECT_EQ(back.error().code, WireErrorCode::VersionMismatch);
    EXPECT_NE(back.error().message.find("wire version 17"), std::string::npos) << back.error().message;
    EXPECT_NE(back.error().message.find("speaks 16"), std::string::npos) << back.error().message;
}

TEST(Wire, EmptyInputIsAnError) {
    const auto back = decode({});
    ASSERT_FALSE(back.has_value());
    EXPECT_EQ(back.error().code, WireErrorCode::Empty);
}

TEST(Wire, EveryTruncationAndLeftoverByteIsRefused) {
    auto bytes = encode(Sample{});
    for (std::size_t cut = 1; cut < bytes.size(); ++cut) {
        const auto back = decode({bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut)});
        ASSERT_FALSE(back.has_value()) << "cut at " << cut;
        EXPECT_EQ(back.error().code, WireErrorCode::Damaged) << "cut at " << cut;
    }
    bytes.push_back(0);
    EXPECT_FALSE(decode(bytes).has_value());
}

TEST(Wire, NonCanonicalAndOutOfRangeValuesAreRefused) {
    const std::vector<std::vector<std::uint8_t>> bad_u32{
        {0x80, 0x00},                          // a number with a second encoding
        {0xFF, 0xFF, 0xFF, 0xFF, 0x1F},        // over 32 bits
        {0x80, 0x80, 0x80, 0x80, 0x80, 0x01},  // too long
    };
    for (const auto& bytes : bad_u32) {
        ByteReader reader(bytes);
        EXPECT_EQ(reader.read_u32("value"), 0U);
        EXPECT_FALSE(reader.finish().has_value());
    }
    const std::vector<std::uint8_t> two{2};
    ByteReader boolean(two);
    EXPECT_FALSE(boolean.read_bool("flag"));
    EXPECT_FALSE(boolean.ok());
}

TEST(Wire, ADamagedLengthNeverAllocates) {
    const std::vector<std::uint8_t> huge{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 1, 2};
    ByteReader reader(huge);
    EXPECT_EQ(reader.read_count("bodies", 1'000'000), 0U);
    EXPECT_FALSE(reader.ok());
}

TEST(Wire, InvalidUtf8IsRefused) {
    const std::vector<std::vector<std::uint8_t>> texts{{1, 0xFF}, {2, 0xC0, 0xAF}, {3, 0xED, 0xA0, 0x80}, {1, 0xC3}};
    for (const auto& text : texts) {
        ByteReader reader(text);
        EXPECT_TRUE(reader.read_string("name", 16).empty());
        const auto done = reader.finish();
        ASSERT_FALSE(done.has_value());
        EXPECT_NE(done.error().message.find("`name`"), std::string::npos) << done.error().message;
    }
}

TEST(Wire, RandomBytesNeverCrash) {
    auto rng = retreat::coresdk_rng::RetreatRng::from_seed(99);
    for (int round = 0; round < 20'000; ++round) {
        std::vector<std::uint8_t> bytes(rng.next_u64() % 48);
        for (std::uint8_t& byte : bytes) {
            byte = static_cast<std::uint8_t>(rng.next_u64());
        }
        if (!bytes.empty() && (rng.next_u64() & 1U) != 0) {
            bytes[0] = wire_version;
        }
        const auto back = decode(bytes);
        if (back) {
            EXPECT_LE(back->name.size(), 64U);
        }
    }
}

}  // namespace
