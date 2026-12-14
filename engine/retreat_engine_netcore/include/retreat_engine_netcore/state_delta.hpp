// Delta encoding of server states (port of net/state_delta.rs without the send budget, priority, quantization and
// held-back entities, which are task N4). Pure: no World.
//
// - A value (a body's state or a module value) equal to the one listed last is *resting*: it is listed
//   listed_unchanged_broadcasts more broadcasts (loss) and then omitted. Omitted means unchanged.
// - Removals are explicit, repeated as often, and cancelled if the key comes back.
// - Every message carries the roster, a fold of the hashes of everything the client should hold. A client whose own
//   fold differs asks for a full state (Input::full_wanted). Full states go to a joining client and to one that
//   asked; nothing is periodic.
// Every client has its own encoder.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/byte_io.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"

namespace retreat::engine_netcore {

inline constexpr std::uint32_t listed_unchanged_broadcasts = 3;
// Payload of one state message (an unreliable datagram holds 1150; the rest is its header).
inline constexpr std::size_t max_state_payload_bytes = 1100;
inline constexpr std::size_t max_bodies_per_state_message = 8;
// Messages one broadcast may be cut into (nothing budgets a broadcast yet: task N4).
inline constexpr std::size_t max_state_chunks = 4096;
inline constexpr float position_tolerance = 1e-3F;
inline constexpr float velocity_tolerance = 1e-2F;

// One replicated body. A field whose kind `synced` does not list is zero (identity rotation, false).
struct BodyState {
    std::string name;
    engine_api::PhysicsBody description;
    engine_api::Replicated synced;
    coresdk_math::Vec3 translation;
    coresdk_math::Quat rotation;
    coresdk_math::Vec3 linear_velocity;
    coresdk_math::Vec3 angular_velocity;
    bool sleeping = false;
};

// Everything a state replicates: bodies sorted by name, module values sorted by (entity, id).
struct ReplicatedState {
    std::vector<BodyState> bodies;
    std::vector<engine_api::NetValue> values;
};

// A body as a message lists it: its description (shape and synced kinds) only when the client may not know it.
struct SentBody {
    BodyState state;
    bool with_shape = true;
};

struct RemovedKey {
    enum class Kind : std::uint8_t { Body = 1, Value = 2 };
    Kind kind = Kind::Body;
    std::string entity;
    std::string id;  // empty for a body

    [[nodiscard]] auto operator<=>(const RemovedKey&) const = default;
};

// What one broadcast to one client lists (also one message's part of it).
struct StateLists {
    std::vector<SentBody> bodies;
    std::vector<engine_api::NetValue> values;
    std::vector<RemovedKey> removed;
};

struct EncodedState {
    bool full = false;
    std::uint32_t roster = 0;
    StateLists lists{};
};

void write_sent_body(engine_api::ByteWriter& writer, const SentBody& body);
[[nodiscard]] SentBody read_sent_body(engine_api::ByteReader& reader);
void write_net_value(engine_api::ByteWriter& writer, const engine_api::NetValue& value);
[[nodiscard]] engine_api::NetValue read_net_value(engine_api::ByteReader& reader);
void write_removed_key(engine_api::ByteWriter& writer, const RemovedKey& key);
[[nodiscard]] RemovedKey read_removed_key(engine_api::ByteReader& reader);

class DeltaEncoder {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    // The next broadcast is a full state. The first broadcast always is.
    void request_full_state() {
        force_full_ = true;
    }
    [[nodiscard]] EncodedState encode(const ReplicatedState& state);

private:
    struct Remembered {
        std::uint64_t hash = 0;
        std::uint64_t shape_hash = 0;
        std::uint32_t unchanged = 0;
        std::uint64_t seen = 0;
    };
    using Key = std::pair<std::string, std::string>;  // entity, id (empty for the body)

    // True when the value must be listed; updates the memory and the roster.
    bool note(const Key& key, std::uint64_t hash, std::uint64_t shape_hash, bool& shape_changed);

    std::map<Key, Remembered> remembered_;
    std::map<RemovedKey, std::uint32_t> removals_;  // with how many more broadcasts carry them
    std::uint64_t roster_ = 0;                      // XOR of the remembered hashes
    std::uint64_t broadcasts_ = 0;
    bool force_full_ = false;
};

// Cuts a broadcast into message-sized pieces, in order. Always at least one, so a client hears every tick.
[[nodiscard]] std::vector<StateLists> split_into_chunks(EncodedState encoded);

struct Assembled {
    ReplicatedState state;
    bool in_step = true;  // the client holds what the roster says; false asks for a full state
};

// The client half: rebuilds whole states from what the server lists.
class StateAssembler {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    // Empty when the broadcast must be discarded: not newer than one used, or a delta before any full state.
    [[nodiscard]] std::optional<Assembled> assemble(std::uint64_t tick, const EncodedState& received);
    [[nodiscard]] bool has_baseline() const {
        return has_baseline_;
    }

private:
    std::map<std::string, std::pair<BodyState, std::uint64_t>> bodies_;
    std::map<std::pair<std::string, std::string>, std::pair<engine_api::NetValue, std::uint64_t>> values_;
    std::uint64_t roster_ = 0;
    std::optional<std::uint64_t> newest_tick_;
    bool has_baseline_ = false;
};

// Same within the tolerances (name and description must match; sleeping follows from the motion, but two resting
// bodies must be bit-equal).
[[nodiscard]] bool states_match(const BodyState& left, const BodyState& right);
[[nodiscard]] bool body_lists_match(const std::vector<BodyState>& left, const std::vector<BodyState>& right);
// Each value by its type's NetState match.
[[nodiscard]] bool value_lists_match(const engine_api::NetStateRegistry& registry,
                                     const std::vector<engine_api::NetValue>& predicted,
                                     const std::vector<engine_api::NetValue>& server);

}  // namespace retreat::engine_netcore
