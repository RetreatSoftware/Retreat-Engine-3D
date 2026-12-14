// The binary wire format of network messages: one version byte, then the message's fields in a fixed order, written
// with the contract's ByteWriter and ByteReader (retreat_engine_api/byte_io.hpp, which says how each type is
// encoded). The message types themselves live with the server and client (retreat_engine_netcore).
#pragma once

#include <cstdint>

#include "retreat_engine_api/byte_io.hpp"

namespace retreat::engine_net {

using engine_api::ByteReader;
using engine_api::ByteWriter;
using engine_api::WireError;
using engine_api::WireErrorCode;

// The version of the wire format this build speaks; the first byte of every message. Bump it with any message type
// change. 14: the first C++ format (the Rust build ends at 13, so the two refuse each other). 16: quantized bodies
// and held-back entities (task N4). 17: the server's timing reports
// (task N5). Never 0: a message of the single byte 0 is the transport's heartbeat.
inline constexpr std::uint8_t wire_version = 17;
static_assert(wire_version != 0);

// Starts a message: the version byte.
void write_header(ByteWriter& writer);
// Reads the version byte: Empty when there is nothing, VersionMismatch for another build's message.
void read_header(ByteReader& reader);

}  // namespace retreat::engine_net
