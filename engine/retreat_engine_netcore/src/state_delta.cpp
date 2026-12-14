#include "retreat_engine_netcore/state_delta.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "retreat_coresdk_math/trig.hpp"

namespace retreat::engine_netcore {
namespace {

using engine_api::ByteReader;
using engine_api::ByteWriter;
using engine_api::NetValue;
using engine_api::PhysicsBodyKind;
using engine_api::PhysicsShapeType;

constexpr std::size_t max_name_bytes = 1024;

void write_vec(ByteWriter& writer, coresdk_math::Vec3 v) {
    writer.write_f32(v.x);
    writer.write_f32(v.y);
    writer.write_f32(v.z);
}

coresdk_math::Vec3 read_vec(ByteReader& reader, std::string_view field) {
    const float x = reader.read_f32(field);
    const float y = reader.read_f32(field);
    const float z = reader.read_f32(field);
    return {x, y, z};
}

// FNV-1a 64, written out: it must not change between builds or platforms.
std::uint64_t fnv1a(std::span<const std::uint8_t> bytes) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const std::uint8_t byte : bytes) {
        hash = (hash ^ byte) * 0x00000100000001b3ULL;
    }
    return hash;
}

std::uint64_t body_hash(const BodyState& body) {
    ByteWriter writer;
    write_sent_body(writer, {.state = body, .with_shape = true});
    return fnv1a(writer.bytes());
}

std::uint64_t shape_hash(const BodyState& body) {
    BodyState shape_only;
    shape_only.name = body.name;
    shape_only.description = body.description;
    shape_only.synced = body.synced;
    return body_hash(shape_only);
}

std::uint64_t value_hash(const NetValue& value) {
    ByteWriter writer;
    write_net_value(writer, value);
    return fnv1a(writer.bytes());
}

std::uint32_t fold(std::uint64_t roster) {
    return static_cast<std::uint32_t>(roster ^ (roster >> 32U));
}

bool same_description(const BodyState& a, const BodyState& b) {
    const auto& x = a.description;
    const auto& y = b.description;
    return x.kind == y.kind && x.shape.type == y.shape.type && x.shape.half_extents == y.shape.half_extents &&
           x.shape.radius == y.shape.radius && x.shape.half_height == y.shape.half_height &&
           x.shape_offset == y.shape_offset && a.synced == b.synced;
}

// The angle of the rotation from one to the other: 2 atan2(|vector part|, |w|), exact for small angles.
float rotation_angle(coresdk_math::Quat a, coresdk_math::Quat b) {
    const float w = (a.w * b.w) + (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
    const float x = (a.w * b.x) - (a.x * b.w) - (a.y * b.z) + (a.z * b.y);
    const float y = (a.w * b.y) + (a.x * b.z) - (a.y * b.w) - (a.z * b.x);
    const float z = (a.w * b.z) - (a.x * b.y) + (a.y * b.x) - (a.z * b.w);
    return 2.0F * coresdk_math::arctangent2(std::sqrt((x * x) + (y * y) + (z * z)), std::fabs(w));
}

float distance(coresdk_math::Vec3 a, coresdk_math::Vec3 b) {
    const coresdk_math::Vec3 apart = a - b;
    return std::sqrt(coresdk_math::dot(apart, apart));
}

}  // namespace

void write_sent_body(ByteWriter& writer, const SentBody& body) {
    const BodyState& state = body.state;
    writer.write_string(state.name);
    writer.write_bool(body.with_shape);
    if (body.with_shape) {
        const auto& description = state.description;
        writer.write_u8(static_cast<std::uint8_t>(description.kind));
        writer.write_u8(static_cast<std::uint8_t>(description.shape.type));
        write_vec(writer, description.shape.half_extents);
        writer.write_f32(description.shape.radius);
        writer.write_f32(description.shape.half_height);
        write_vec(writer, description.shape_offset);
        writer.write_u8(static_cast<std::uint8_t>((state.synced.pose ? 1U : 0U) | (state.synced.velocity ? 2U : 0U) |
                                                  (state.synced.sleeping ? 4U : 0U)));
    }
    write_vec(writer, state.translation);
    writer.write_f32(state.rotation.x);
    writer.write_f32(state.rotation.y);
    writer.write_f32(state.rotation.z);
    writer.write_f32(state.rotation.w);
    write_vec(writer, state.linear_velocity);
    write_vec(writer, state.angular_velocity);
    writer.write_bool(state.sleeping);
}

SentBody read_sent_body(ByteReader& reader) {
    SentBody body;
    BodyState& state = body.state;
    state.name = reader.read_string("body.name", max_name_bytes);
    body.with_shape = reader.read_bool("body.with_shape");
    if (body.with_shape) {
        auto& description = state.description;
        const std::uint8_t kind = reader.read_u8("body.kind");
        const std::uint8_t type = reader.read_u8("body.shape");
        if (kind > static_cast<std::uint8_t>(PhysicsBodyKind::Fixed) ||
            type > static_cast<std::uint8_t>(PhysicsShapeType::Capsule)) {
            reader.fail("body.kind", "is not a known body kind or shape");
            return body;
        }
        description.kind = static_cast<PhysicsBodyKind>(kind);
        description.shape.type = static_cast<PhysicsShapeType>(type);
        description.shape.half_extents = read_vec(reader, "body.half_extents");
        description.shape.radius = reader.read_f32("body.radius");
        description.shape.half_height = reader.read_f32("body.half_height");
        description.shape_offset = read_vec(reader, "body.shape_offset");
        const std::uint8_t synced = reader.read_u8("body.synced");
        state.synced = {.pose = (synced & 1U) != 0, .velocity = (synced & 2U) != 0, .sleeping = (synced & 4U) != 0};
    }
    state.translation = read_vec(reader, "body.translation");
    state.rotation.x = reader.read_f32("body.rotation");
    state.rotation.y = reader.read_f32("body.rotation");
    state.rotation.z = reader.read_f32("body.rotation");
    state.rotation.w = reader.read_f32("body.rotation");
    state.linear_velocity = read_vec(reader, "body.linear_velocity");
    state.angular_velocity = read_vec(reader, "body.angular_velocity");
    state.sleeping = reader.read_bool("body.sleeping");
    return body;
}

void write_net_value(ByteWriter& writer, const NetValue& value) {
    writer.write_string(value.entity);
    writer.write_string(value.id);
    writer.write_u8(value.version);
    writer.write_bytes(value.data);
}

NetValue read_net_value(ByteReader& reader) {
    NetValue value;
    value.entity = reader.read_string("value.entity", max_name_bytes);
    value.id = reader.read_string("value.id", max_name_bytes);
    value.version = reader.read_u8("value.version");
    value.data = reader.read_bytes("value.data", engine_api::max_module_state_bytes);
    return value;
}

void write_removed_key(ByteWriter& writer, const RemovedKey& key) {
    writer.write_u8(static_cast<std::uint8_t>(key.kind));
    writer.write_string(key.entity);
    writer.write_string(key.id);
}

RemovedKey read_removed_key(ByteReader& reader) {
    RemovedKey key;
    const std::uint8_t kind = reader.read_u8("removed.kind");
    if (kind != static_cast<std::uint8_t>(RemovedKey::Kind::Body) &&
        kind != static_cast<std::uint8_t>(RemovedKey::Kind::Value)) {
        reader.fail("removed.kind", "is not a known kind");
        return key;
    }
    key.kind = static_cast<RemovedKey::Kind>(kind);
    key.entity = reader.read_string("removed.entity", max_name_bytes);
    key.id = reader.read_string("removed.id", max_name_bytes);
    return key;
}

bool DeltaEncoder::note(const Key& key, std::uint64_t hash, std::uint64_t shape, bool& shape_changed) {
    const auto [found, added] = remembered_.try_emplace(key, Remembered{.hash = hash, .shape_hash = shape});
    Remembered& memory = found->second;
    memory.seen = broadcasts_;
    shape_changed = added || memory.shape_hash != shape;
    if (added) {
        roster_ ^= hash;
        return true;
    }
    memory.shape_hash = shape;
    if (memory.hash != hash) {
        roster_ ^= memory.hash ^ hash;
        memory.hash = hash;
        memory.unchanged = 0;
        return true;
    }
    if (memory.unchanged < listed_unchanged_broadcasts) {
        ++memory.unchanged;
        return true;
    }
    return false;
}

EncodedState DeltaEncoder::encode(const ReplicatedState& state) {
    const bool full = force_full_ || broadcasts_ == 0;
    force_full_ = false;
    ++broadcasts_;
    if (full) {
        remembered_.clear();
        removals_.clear();
        roster_ = 0;
    }
    EncodedState encoded;
    encoded.full = full;
    for (const BodyState& body : state.bodies) {
        const Key key{body.name, ""};
        bool shape_changed = false;
        if (note(key, body_hash(body), shape_hash(body), shape_changed)) {
            encoded.lists.bodies.push_back({.state = body, .with_shape = shape_changed});
        }
        removals_.erase({.kind = RemovedKey::Kind::Body, .entity = body.name, .id = ""});
    }
    for (const NetValue& value : state.values) {
        const Key key{value.entity, value.id};
        bool unused = false;
        if (note(key, value_hash(value), 0, unused)) {
            encoded.lists.values.push_back(value);
        }
        removals_.erase({.kind = RemovedKey::Kind::Value, .entity = value.entity, .id = value.id});
    }
    for (auto it = remembered_.begin(); it != remembered_.end();) {
        if (it->second.seen == broadcasts_) {
            ++it;
            continue;
        }
        roster_ ^= it->second.hash;
        const auto& [entity, id] = it->first;
        removals_.insert_or_assign(
            RemovedKey{
                .kind = id.empty() ? RemovedKey::Kind::Body : RemovedKey::Kind::Value, .entity = entity, .id = id},
            listed_unchanged_broadcasts + 1);
        it = remembered_.erase(it);
    }
    for (auto it = removals_.begin(); it != removals_.end();) {
        encoded.lists.removed.push_back(it->first);
        it = --it->second == 0 ? removals_.erase(it) : std::next(it);
    }
    encoded.roster = fold(roster_);
    return encoded;
}

std::vector<StateLists> split_into_chunks(EncodedState encoded) {
    std::vector<StateLists> chunks;
    StateLists current;
    std::size_t used = 0;
    const auto make_room = [&](std::size_t size, bool body) {
        const bool empty = current.bodies.empty() && current.values.empty() && current.removed.empty();
        if (!empty && (used + size > max_state_payload_bytes ||
                       (body && current.bodies.size() >= max_bodies_per_state_message))) {
            chunks.push_back(std::move(current));
            current = {};
            used = 0;
        }
        used += size;
    };
    for (RemovedKey& key : encoded.lists.removed) {
        ByteWriter writer;
        write_removed_key(writer, key);
        make_room(writer.bytes().size(), false);
        current.removed.push_back(std::move(key));
    }
    for (SentBody& body : encoded.lists.bodies) {
        ByteWriter writer;
        write_sent_body(writer, body);
        make_room(writer.bytes().size(), true);
        current.bodies.push_back(std::move(body));
    }
    for (NetValue& value : encoded.lists.values) {
        ByteWriter writer;
        write_net_value(writer, value);
        make_room(writer.bytes().size(), false);
        current.values.push_back(std::move(value));
    }
    chunks.push_back(std::move(current));
    return chunks;
}

std::optional<Assembled> StateAssembler::assemble(std::uint64_t tick, const EncodedState& received) {
    if (newest_tick_.has_value() && tick <= *newest_tick_) {
        return std::nullopt;
    }
    if (received.full) {
        bodies_.clear();
        values_.clear();
        roster_ = 0;
        has_baseline_ = true;
    } else if (!has_baseline_) {
        return std::nullopt;
    }
    newest_tick_ = tick;
    for (const RemovedKey& key : received.lists.removed) {
        if (key.kind == RemovedKey::Kind::Body) {
            if (const auto found = bodies_.find(key.entity); found != bodies_.end()) {
                roster_ ^= found->second.second;
                bodies_.erase(found);
            }
        } else if (const auto found = values_.find({key.entity, key.id}); found != values_.end()) {
            roster_ ^= found->second.second;
            values_.erase(found);
        }
    }
    bool complete = true;
    for (const SentBody& sent : received.lists.bodies) {
        BodyState state = sent.state;
        const auto known = bodies_.find(state.name);
        if (!sent.with_shape) {
            if (known == bodies_.end()) {
                complete = false;
                continue;
            }
            state.description = known->second.first.description;
            state.synced = known->second.first.synced;
        }
        const std::uint64_t hash = body_hash(state);
        if (known != bodies_.end()) {
            roster_ ^= known->second.second;
        }
        roster_ ^= hash;
        bodies_.insert_or_assign(state.name, std::pair{state, hash});
    }
    for (const NetValue& value : received.lists.values) {
        const std::pair key{value.entity, value.id};
        const std::uint64_t hash = value_hash(value);
        if (const auto known = values_.find(key); known != values_.end()) {
            roster_ ^= known->second.second;
        }
        roster_ ^= hash;
        values_.insert_or_assign(key, std::pair{value, hash});
    }
    Assembled assembled;
    assembled.in_step = complete && fold(roster_) == received.roster;
    assembled.state.bodies.reserve(bodies_.size());
    for (const auto& [name, entry] : bodies_) {
        assembled.state.bodies.push_back(entry.first);
    }
    assembled.state.values.reserve(values_.size());
    for (const auto& [key, entry] : values_) {
        assembled.state.values.push_back(entry.first);
    }
    return assembled;
}

bool states_match(const BodyState& left, const BodyState& right) {
    // Two resting bodies must be equal to the bit: they never move again, so a difference within the tolerance would
    // keep the machines' state.hash apart for good.
    if (left.sleeping && right.sleeping &&
        (!(left.translation == right.translation) || left.rotation.x != right.rotation.x ||
         left.rotation.y != right.rotation.y || left.rotation.z != right.rotation.z ||
         left.rotation.w != right.rotation.w)) {
        return false;
    }
    return left.name == right.name && same_description(left, right) &&
           distance(left.translation, right.translation) <= position_tolerance &&
           rotation_angle(left.rotation, right.rotation) <= position_tolerance &&
           distance(left.linear_velocity, right.linear_velocity) <= velocity_tolerance &&
           distance(left.angular_velocity, right.angular_velocity) <= velocity_tolerance;
}

bool body_lists_match(const std::vector<BodyState>& left, const std::vector<BodyState>& right) {
    return std::ranges::equal(left, right, &states_match);
}

bool value_lists_match(const engine_api::NetStateRegistry& registry, const std::vector<NetValue>& predicted,
                       const std::vector<NetValue>& server) {
    return std::ranges::equal(predicted, server, [&registry](const NetValue& mine, const NetValue& theirs) {
        const engine_api::NetStateType* type = registry.find(theirs.id);
        return mine.entity == theirs.entity && mine.id == theirs.id && mine.version == theirs.version &&
               type != nullptr && type->matches(mine.data, theirs.data);
    });
}

}  // namespace retreat::engine_netcore
