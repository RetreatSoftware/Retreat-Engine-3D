// Delta encoding of server states with a byte budget per client (port of net/state_delta.rs). Pure: no World.
//
// - A value (a body's quantized state or a module value) equal to the one listed last is *resting*: it is listed
//   listed_unchanged_broadcasts more broadcasts (loss) and then omitted. Omitted means unchanged.
// - Values are grouped by entity name; an entity is listed or held back as a whole.
// - Budget: first what must arrive (a full state, an entity new to the client, SendContext::must), then the others
//   by priority, stopping at the first that does not fit, but always at least one. A held-back entity keeps its old
//   memory (listed later, never lost) and its name_tag goes in `deferred`, so the client knows it is stale there.
// - Priority accumulates while an entity waits, 1 / (1 + distance / priority_distance) a broadcast, so far
//   entities are listed later, never never.
// - Removals are explicit, repeated, and cancelled if the key comes back.
// - Every message carries the roster, a fold of the hashes of everything the client should hold. A client whose own
//   fold differs asks for a full state (Input::full_wanted). Nothing is periodic.
// Every client has its own encoder.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/byte_io.hpp"
#include "retreat_engine_api/net.hpp"
#include "retreat_engine_api/net_state.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_netcore/quantize.hpp"

namespace retreat::engine_netcore {

inline constexpr std::uint32_t listed_unchanged_broadcasts = 3;
// Payload of one state message (an unreliable datagram holds 1150; the rest is its header).
inline constexpr std::size_t max_state_payload_bytes = 1100;
inline constexpr std::size_t max_bodies_per_state_message = 8;
// Messages one broadcast may be cut into (what must arrive is not bounded by the budget).
inline constexpr std::size_t max_state_chunks = 4096;
// Bytes one broadcast sends a client beyond what must arrive.
inline constexpr std::size_t default_send_budget_bytes = 2400;
// Distance (m) at which an entity gains half as much priority per broadcast as one at the viewer.
inline constexpr float priority_distance = 10.0F;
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

// What a body is: sent when a client first gets it or it changed.
struct BodyShape {
    engine_api::PhysicsBody description;
    engine_api::Replicated synced;
};

// A body as a message lists it: quantized, its shape only when the client may not know it.
struct SentBody {
    std::string name;
    std::optional<BodyShape> shape;
    WireVec3 translation{};
    WireRotation rotation{};
    WireVec3 linear_velocity{};
    WireVec3 angular_velocity{};
    bool sleeping = false;
};

// The wire form of a body state (with its shape), and the state it stands for.
[[nodiscard]] SentBody quantize_body(const BodyState& body);
[[nodiscard]] BodyState dequantize_body(const SentBody& body, const BodyShape& shape);

// The 16-bit tag of an entity name in a message's `deferred` list. Two names may share one; the client then leaves
// both out of one comparison.
[[nodiscard]] std::uint16_t name_tag(std::string_view name);

struct RemovedKey {
    // Entity: the body and every value of it.
    enum class Kind : std::uint8_t { Entity = 1, Body = 2, Value = 3 };
    Kind kind = Kind::Body;
    std::string entity;
    std::string id;  // empty except for a value

    [[nodiscard]] auto operator<=>(const RemovedKey&) const = default;
};

// What one broadcast to one client lists (also one message's part of it).
struct StateLists {
    std::vector<SentBody> bodies;
    std::vector<engine_api::NetValue> values;
    std::vector<RemovedKey> removed;
    std::vector<std::uint16_t> deferred;  // name_tags of held-back entities
};

struct EncodedState {
    bool full = false;
    std::uint32_t roster = 0;
    StateLists lists{};
    std::size_t bytes = 0;  // of the lists, as the budget counts them (not on the wire)
    // Items this broadcast encoded to measure them: what it lists, not what it sees.
    std::uint64_t encodes = 0;
};

void write_sent_body(engine_api::ByteWriter& writer, const SentBody& body);
[[nodiscard]] SentBody read_sent_body(engine_api::ByteReader& reader);
void write_net_value(engine_api::ByteWriter& writer, const engine_api::NetValue& value);
[[nodiscard]] engine_api::NetValue read_net_value(engine_api::ByteReader& reader);
void write_removed_key(engine_api::ByteWriter& writer, const RemovedKey& key);
[[nodiscard]] RemovedKey read_removed_key(engine_api::ByteReader& reader);

// A body or value of one broadcast, quantized and measured once for every client.
struct PreparedBody {
    SentBody wire;  // with its shape
    std::size_t size = 0;
    std::size_t shape_size = 0;
    std::uint64_t hash = 0;  // of the whole wire body
    std::uint64_t shape_hash = 0;
};

struct PreparedValue {
    engine_api::NetValue value;
    std::size_t size = 0;
    std::uint64_t hash = 0;
};

[[nodiscard]] PreparedBody prepare_body(const BodyState& body);
[[nodiscard]] PreparedValue prepare_value(engine_api::NetValue value);

// One broadcast's world: bodies sorted by name, values by (entity, id).
struct PreparedState {
    std::vector<PreparedBody> bodies;
    std::vector<PreparedValue> values;
    std::uint64_t encodes = 0;  // encodes made preparing it: the same however many clients it goes to
};

// Takes the values over (move the state in when it is not needed afterwards).
[[nodiscard]] PreparedState prepare_state(ReplicatedState state);

// What one client may see of a broadcast, pointing into its PreparedState; sorted like it.
struct StateView {
    std::vector<const PreparedBody*> bodies;
    std::vector<const PreparedValue*> values;
};

[[nodiscard]] StateView whole_view(const PreparedState& state);

// How one client's broadcast is chosen.
struct SendContext {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
    std::size_t budget = default_send_budget_bytes;
    // Where the client sees from, if anywhere.
    std::optional<coresdk_math::Vec3> viewer;
    // Listed whenever changed, whatever the budget: the client's own character and its private entities. The names
    // point into the server's picture of the world.
    std::set<std::string_view> must;
    // Where entities are (priority by distance), owned by the caller; one without a position counts as near.
    const std::map<std::string, coresdk_math::Vec3, std::less<>>* positions = nullptr;
};

class DeltaEncoder {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
public:
    // The next broadcast is a full state. The first broadcast always is.
    void request_full_state() {
        force_full_ = true;
    }
    [[nodiscard]] EncodedState encode(const StateView& view, const SendContext& context);
    // How often an entity was looked up by name: only one new to the client is (tests hold the send cost by it).
    [[nodiscard]] std::uint64_t name_searches() const {
        return name_searches_;
    }

private:
    struct Remembered {
        std::uint64_t hash = 0;
        std::uint64_t shape_hash = 0;
        std::uint32_t unchanged = 0;
        std::uint64_t seen = 0;
    };
    // Why one key is listed: the client has nothing of it, it changed, loss guard, or resting (omitted).
    enum class Need : std::uint8_t { New, Changed, Guard, Rest };
    // What the client has of one entity. Never kept empty.
    struct EntityMemory {
        std::optional<Remembered> body;
        std::vector<std::pair<std::string, Remembered>> values;  // by id, sorted
        float priority = 0.0F;                                   // gained while it waits
    };
    struct EntityPlan;
    struct Plans;

    [[nodiscard]] Plans plan(const StateView& view, const SendContext& context, bool full);
    [[nodiscard]] std::vector<bool> choose(const Plans& plans, const SendContext& context, EncodedState& encoded);
    void commit(const Plans& plans, const EntityPlan& entity, bool listed, EncodedState& encoded);
    void update(Remembered& slot, Need need, bool listed, std::uint64_t hash, std::uint64_t shape_hash);
    void forget_gone_keys();
    [[nodiscard]] static Need need_of(const Remembered* memory, std::uint64_t hash);

    // By entity name, in the order of a view (bytes), so a broadcast walks both together without searching.
    std::map<std::string, EntityMemory, std::less<>> memory_;
    std::uint64_t name_searches_ = 0;
    std::map<RemovedKey, std::uint32_t> removals_;  // with how many more broadcasts carry them
    std::uint64_t roster_ = 0;                      // XOR of the remembered hashes
    std::uint64_t broadcasts_ = 0;
    bool force_full_ = false;
};

// Cuts a broadcast into message-sized pieces, in order. Always at least one, so a client hears every tick.
[[nodiscard]] std::vector<StateLists> split_into_chunks(EncodedState encoded);

struct Assembled {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
    ReplicatedState state;
    // Entities whose values are older than the tick (held back by the server's budget).
    std::set<std::string, std::less<>> stale;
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
    struct Held {
        BodyShape shape;
        BodyState state;
        std::uint64_t hash = 0;
    };

    void remove(const RemovedKey& key);

    std::map<std::string, Held, std::less<>> bodies_;
    std::map<std::pair<std::string, std::string>, std::pair<engine_api::NetValue, std::uint64_t>> values_;
    std::uint64_t roster_ = 0;
    std::optional<std::uint64_t> newest_tick_;
    bool has_baseline_ = false;
};

// A held-back entity's values in `server` are older than its tick: this machine's own state of that tick stands in
// for the whole entity (every body and value of it), so it is no difference. An entity `own` has nothing of keeps
// the server's.
void keep_own_stale(ReplicatedState& server, const ReplicatedState& own,
                    const std::set<std::string, std::less<>>& stale);

// Same within the tolerances (name and description must match; sleeping follows from the motion, but two resting
// bodies must be bit-equal).
[[nodiscard]] bool states_match(const BodyState& left, const BodyState& right);
[[nodiscard]] bool body_lists_match(const std::vector<BodyState>& left, const std::vector<BodyState>& right);
// Each value by its type's NetState match.
[[nodiscard]] bool value_lists_match(const engine_api::NetStateRegistry& registry,
                                     const std::vector<engine_api::NetValue>& predicted,
                                     const std::vector<engine_api::NetValue>& server);

}  // namespace retreat::engine_netcore
