#include "retreat_engine_netcore/messages.hpp"

#include <utility>

namespace retreat::engine_netcore {
namespace {

using engine_net::ByteReader;
using engine_net::ByteWriter;

enum class ClientTag : std::uint8_t { Hello = 1, Input = 2 };
enum class ServerTag : std::uint8_t { Welcome = 1, State = 2, Goodbye = 3, Timing = 4 };

// The byte count bounds every list too (ByteReader::read_count).
constexpr std::size_t max_decoded_count = std::size_t{64} * 1024;

void write_entry(ByteWriter& writer, const InputEntry& entry) {
    writer.write_u64(entry.seq);
    writer.write_u64(entry.tick);
    writer.write_u64(entry.lines.size());
    for (const std::string& line : entry.lines) {
        writer.write_string(line);
    }
}

InputEntry read_entry(ByteReader& reader) {
    InputEntry entry;
    entry.seq = reader.read_u64("entry.seq");
    entry.tick = reader.read_u64("entry.tick");
    const std::size_t count = reader.read_count("entry.lines", max_decoded_count);
    for (std::size_t index = 0; index < count && reader.ok(); ++index) {
        entry.lines.push_back(reader.read_string("entry.line", max_decoded_line_bytes));
    }
    return entry;
}

Hello read_hello(ByteReader& reader) {
    Hello hello;
    hello.nonce = reader.read_u64("hello.nonce");
    if (reader.read_bool("hello.has_token")) {
        hello.token = reader.read_string("hello.token", max_decoded_token_bytes);
    }
    if (reader.read_bool("hello.has_resume_of")) {
        hello.resume_of = reader.read_u32("hello.resume_of");
    }
    return hello;
}

Input read_input(ByteReader& reader) {
    Input input;
    input.tick = reader.read_u64("input.tick");
    input.newest = reader.read_u64("input.newest");
    const std::size_t count = reader.read_count("input.entries", max_decoded_count);
    for (std::size_t index = 0; index < count && reader.ok(); ++index) {
        input.entries.push_back(read_entry(reader));
    }
    input.full_wanted = reader.read_u64("input.full_wanted");
    return input;
}

State read_state(ByteReader& reader) {
    State state;
    state.tick = reader.read_u64("state.tick");
    state.input_tick = reader.read_u64("state.input_tick");
    state.inputs_received = reader.read_u64("state.inputs_received");
    state.full = reader.read_bool("state.full");
    state.roster = reader.read_u32("state.roster");
    state.chunk = reader.read_u32("state.chunk");
    state.chunks = reader.read_u32("state.chunks");
    std::size_t count = reader.read_count("state.removed", max_decoded_count);
    for (std::size_t index = 0; index < count && reader.ok(); ++index) {
        state.lists.removed.push_back(read_removed_key(reader));
    }
    count = reader.read_count("state.deferred", max_decoded_count);
    for (std::size_t index = 0; index < count && reader.ok(); ++index) {
        const std::uint32_t tag = reader.read_u32("state.deferred");
        if (tag > 0xFFFFU) {
            reader.fail("state.deferred", "is not a name tag");
        }
        state.lists.deferred.push_back(static_cast<std::uint16_t>(tag));
    }
    count = reader.read_count("state.bodies", max_decoded_count);
    for (std::size_t index = 0; index < count && reader.ok(); ++index) {
        state.lists.bodies.push_back(read_sent_body(reader));
    }
    count = reader.read_count("state.values", max_decoded_count);
    for (std::size_t index = 0; index < count && reader.ok(); ++index) {
        state.lists.values.push_back(read_net_value(reader));
    }
    return state;
}

template <class Message>
std::expected<Message, engine_net::WireError> finished(ByteReader& reader, Message message) {
    if (std::expected<void, engine_net::WireError> end = reader.finish(); !end.has_value()) {
        return std::unexpected(std::move(end.error()));
    }
    return message;
}

}  // namespace

const char* goodbye_text(GoodbyeReason reason) {
    switch (reason) {
        case GoodbyeReason::Replaced:
            return "you joined from another place";
        case GoodbyeReason::Kicked:
            return "the server disconnected this client for breaking its limits";
        case GoodbyeReason::Denied:
            return "the server did not accept this login";
        case GoodbyeReason::ServerFull:
            return "the server is full";
        case GoodbyeReason::JoinTimeout:
            return "joining took too long";
    }
    return "the server closed the connection";
}

std::vector<std::uint8_t> encode_client_message(const ClientMessage& message) {
    ByteWriter writer;
    engine_net::write_header(writer);
    if (const Hello* hello = std::get_if<Hello>(&message)) {
        writer.write_u8(static_cast<std::uint8_t>(ClientTag::Hello));
        writer.write_u64(hello->nonce);
        writer.write_bool(hello->token.has_value());
        if (hello->token.has_value()) {
            writer.write_string(*hello->token);
        }
        writer.write_bool(hello->resume_of.has_value());
        if (hello->resume_of.has_value()) {
            writer.write_u32(*hello->resume_of);
        }
    } else {
        const auto& input = std::get<Input>(message);
        writer.write_u8(static_cast<std::uint8_t>(ClientTag::Input));
        writer.write_u64(input.tick);
        writer.write_u64(input.newest);
        writer.write_u64(input.entries.size());
        for (const InputEntry& entry : input.entries) {
            write_entry(writer, entry);
        }
        writer.write_u64(input.full_wanted);
    }
    return writer.take();
}

std::vector<std::uint8_t> encode_server_message(const ServerMessage& message) {
    ByteWriter writer;
    engine_net::write_header(writer);
    if (const Welcome* welcome = std::get_if<Welcome>(&message)) {
        writer.write_u8(static_cast<std::uint8_t>(ServerTag::Welcome));
        writer.write_u64(welcome->nonce);
        writer.write_u32(welcome->client_id);
        writer.write_u64(welcome->tick);
    } else if (const Goodbye* goodbye = std::get_if<Goodbye>(&message)) {
        writer.write_u8(static_cast<std::uint8_t>(ServerTag::Goodbye));
        writer.write_u8(static_cast<std::uint8_t>(goodbye->reason));
    } else if (const Timing* timing = std::get_if<Timing>(&message)) {
        writer.write_u8(static_cast<std::uint8_t>(ServerTag::Timing));
        writer.write_i64(timing->report.slack);
        writer.write_u64(timing->report.oldest_tick);
    } else {
        const auto& state = std::get<State>(message);
        writer.write_u8(static_cast<std::uint8_t>(ServerTag::State));
        writer.write_u64(state.tick);
        writer.write_u64(state.input_tick);
        writer.write_u64(state.inputs_received);
        writer.write_bool(state.full);
        writer.write_u32(state.roster);
        writer.write_u32(state.chunk);
        writer.write_u32(state.chunks);
        writer.write_u64(state.lists.removed.size());
        for (const RemovedKey& key : state.lists.removed) {
            write_removed_key(writer, key);
        }
        writer.write_u64(state.lists.deferred.size());
        for (const std::uint16_t tag : state.lists.deferred) {
            writer.write_u32(tag);
        }
        writer.write_u64(state.lists.bodies.size());
        for (const SentBody& body : state.lists.bodies) {
            write_sent_body(writer, body);
        }
        writer.write_u64(state.lists.values.size());
        for (const engine_api::NetValue& value : state.lists.values) {
            write_net_value(writer, value);
        }
    }
    return writer.take();
}

std::expected<ClientMessage, engine_net::WireError> decode_client_message(std::span<const std::uint8_t> bytes) {
    ByteReader reader(bytes);
    engine_net::read_header(reader);
    const std::uint8_t tag = reader.read_u8("client.tag");
    ClientMessage message;
    if (tag == static_cast<std::uint8_t>(ClientTag::Hello)) {
        message = read_hello(reader);
    } else if (tag == static_cast<std::uint8_t>(ClientTag::Input)) {
        message = read_input(reader);
    } else {
        reader.fail("client.tag", "is not a message of a client");
    }
    return finished(reader, std::move(message));
}

std::expected<ServerMessage, engine_net::WireError> decode_server_message(std::span<const std::uint8_t> bytes) {
    ByteReader reader(bytes);
    engine_net::read_header(reader);
    const std::uint8_t tag = reader.read_u8("server.tag");
    ServerMessage message;
    if (tag == static_cast<std::uint8_t>(ServerTag::Welcome)) {
        Welcome welcome;
        welcome.nonce = reader.read_u64("welcome.nonce");
        welcome.client_id = reader.read_u32("welcome.client_id");
        welcome.tick = reader.read_u64("welcome.tick");
        message = welcome;
    } else if (tag == static_cast<std::uint8_t>(ServerTag::State)) {
        message = read_state(reader);
    } else if (tag == static_cast<std::uint8_t>(ServerTag::Goodbye)) {
        const std::uint8_t reason = reader.read_u8("goodbye.reason");
        if (reason < static_cast<std::uint8_t>(GoodbyeReason::Replaced) ||
            reason > static_cast<std::uint8_t>(GoodbyeReason::JoinTimeout)) {
            reader.fail("goodbye.reason", "is not a known reason");
        } else {
            message = Goodbye{.reason = static_cast<GoodbyeReason>(reason)};
        }
    } else if (tag == static_cast<std::uint8_t>(ServerTag::Timing)) {
        Timing timing;
        timing.report.slack = reader.read_i64("timing.slack");
        timing.report.oldest_tick = reader.read_u64("timing.oldest_tick");
        message = timing;
    } else {
        reader.fail("server.tag", "is not a message of a server");
    }
    return finished(reader, message);
}

std::size_t encoded_entry_bytes(const InputEntry& entry) {
    ByteWriter writer;
    write_entry(writer, entry);
    return writer.bytes().size();
}

}  // namespace retreat::engine_netcore
