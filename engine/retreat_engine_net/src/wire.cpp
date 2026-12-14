#include "retreat_engine_net/wire.hpp"

namespace retreat::engine_net {

void write_header(ByteWriter& writer) {
    writer.write_u8(wire_version);
}

void read_header(ByteReader& reader) {
    reader.read_version(wire_version);
}

}  // namespace retreat::engine_net
