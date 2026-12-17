#include "retreat_engine_netcore/state_delta.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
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

float distance(coresdk_math::Vec3 a, coresdk_math::Vec3 b) {
    const coresdk_math::Vec3 apart = a - b;
    return std::sqrt(coresdk_math::dot(apart, apart));
}

// FNV-1a 64, written out: it must not change between builds or platforms.
constexpr std::uint64_t fnv_offset = 0xcbf29ce484222325ULL;
constexpr std::uint64_t fnv_prime = 0x00000100000001b3ULL;
std::uint64_t fnv1a(std::span<const std::uint8_t> bytes) {
    std::uint64_t hash = fnv_offset;
    for (const std::uint8_t byte : bytes) {
        hash = (hash ^ byte) * fnv_prime;
    }
    return hash;
}

// Encodes `item` into `scratch` (reused, so measuring does not allocate) and returns its size.
template <class Item>
std::size_t encoded_size(ByteWriter& scratch, const Item& item, void (*write)(ByteWriter&, const Item&)) {
    scratch.clear();
    write(scratch, item);
    return scratch.bytes().size();
}

std::uint64_t body_hash(const SentBody& body) {
    ByteWriter writer;
    write_sent_body(writer, body);
    return fnv1a(writer.bytes());
}

std::uint64_t value_hash(const NetValue& value) {
    ByteWriter writer;
    write_net_value(writer, value);
    return fnv1a(writer.bytes());
}

void write_tag(ByteWriter& writer, const std::uint16_t& tag) {
    writer.write_u32(tag);
}

void write_shape(ByteWriter& writer, const BodyShape& shape) {
    const auto& description = shape.description;
    writer.write_u8(static_cast<std::uint8_t>(description.kind));
    writer.write_u8(static_cast<std::uint8_t>(description.shape.type));
    write_vec(writer, description.shape.half_extents);
    writer.write_f32(description.shape.radius);
    writer.write_f32(description.shape.half_height);
    write_vec(writer, description.shape_offset);
    writer.write_u8(static_cast<std::uint8_t>((shape.synced.pose ? 1U : 0U) | (shape.synced.velocity ? 2U : 0U) |
                                              (shape.synced.sleeping ? 4U : 0U)));
}

BodyShape read_shape(ByteReader& reader) {
    BodyShape shape;
    auto& description = shape.description;
    const std::uint8_t kind = reader.read_u8("body.kind");
    const std::uint8_t type = reader.read_u8("body.shape");
    if (kind > static_cast<std::uint8_t>(PhysicsBodyKind::Fixed) ||
        type > static_cast<std::uint8_t>(PhysicsShapeType::Capsule)) {
        reader.fail("body.kind", "is not a known body kind or shape");
        return shape;
    }
    description.kind = static_cast<PhysicsBodyKind>(kind);
    description.shape.type = static_cast<PhysicsShapeType>(type);
    description.shape.half_extents = read_vec(reader, "body.half_extents");
    description.shape.radius = reader.read_f32("body.radius");
    description.shape.half_height = reader.read_f32("body.half_height");
    description.shape_offset = read_vec(reader, "body.shape_offset");
    const std::uint8_t synced = reader.read_u8("body.synced");
    shape.synced = {.pose = (synced & 1U) != 0, .velocity = (synced & 2U) != 0, .sleeping = (synced & 4U) != 0};
    return shape;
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

}  // namespace

SentBody quantize_body(const BodyState& body) {
    return {.name = body.name,
            .shape = BodyShape{.description = body.description, .synced = body.synced},
            .translation = quantize_vec3(body.translation, position_step),
            .rotation = quantize_rotation(body.rotation),
            .linear_velocity = quantize_vec3(body.linear_velocity, velocity_step),
            .angular_velocity = quantize_vec3(body.angular_velocity, velocity_step),
            .sleeping = body.sleeping};
}

BodyState dequantize_body(const SentBody& body, const BodyShape& shape) {
    return {.name = body.name,
            .description = shape.description,
            .synced = shape.synced,
            .translation = dequantize_vec3(body.translation, position_step),
            .rotation = dequantize_rotation(body.rotation),
            .linear_velocity = dequantize_vec3(body.linear_velocity, velocity_step),
            .angular_velocity = dequantize_vec3(body.angular_velocity, velocity_step),
            .sleeping = body.sleeping};
}

std::uint16_t name_tag(std::string_view name) {
    std::uint64_t hash = fnv_offset;
    for (const char character : name) {
        hash = (hash ^ static_cast<std::uint8_t>(character)) * fnv_prime;
    }
    return static_cast<std::uint16_t>(hash ^ (hash >> 16U) ^ (hash >> 32U) ^ (hash >> 48U));
}

void write_sent_body(ByteWriter& writer, const SentBody& body) {
    writer.write_string(body.name);
    writer.write_bool(body.shape.has_value());
    if (body.shape.has_value()) {
        write_shape(writer, *body.shape);
    }
    write_wire_vec3(writer, body.translation);
    write_wire_rotation(writer, body.rotation);
    write_wire_vec3(writer, body.linear_velocity);
    write_wire_vec3(writer, body.angular_velocity);
    writer.write_bool(body.sleeping);
}

SentBody read_sent_body(ByteReader& reader) {
    SentBody body;
    body.name = reader.read_string("body.name", max_name_bytes);
    if (reader.read_bool("body.with_shape")) {
        body.shape = read_shape(reader);
    }
    body.translation = read_wire_vec3(reader, "body.translation");
    body.rotation = read_wire_rotation(reader);
    body.linear_velocity = read_wire_vec3(reader, "body.linear_velocity");
    body.angular_velocity = read_wire_vec3(reader, "body.angular_velocity");
    body.sleeping = reader.read_bool("body.sleeping");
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
    if (kind < static_cast<std::uint8_t>(RemovedKey::Kind::Entity) ||
        kind > static_cast<std::uint8_t>(RemovedKey::Kind::Value)) {
        reader.fail("removed.kind", "is not a known kind");
        return key;
    }
    key.kind = static_cast<RemovedKey::Kind>(kind);
    key.entity = reader.read_string("removed.entity", max_name_bytes);
    key.id = reader.read_string("removed.id", max_name_bytes);
    return key;
}

namespace {

PreparedBody prepare_body_with(ByteWriter& scratch, const BodyState& body) {
    PreparedBody prepared;
    prepared.wire = quantize_body(body);
    scratch.clear();
    write_shape(scratch, *prepared.wire.shape);
    prepared.shape_size = scratch.bytes().size();
    prepared.shape_hash = fnv1a(scratch.bytes());
    scratch.clear();
    write_sent_body(scratch, prepared.wire);
    prepared.size = scratch.bytes().size() - prepared.shape_size;
    prepared.hash = fnv1a(scratch.bytes());
    return prepared;
}

PreparedValue prepare_value_with(ByteWriter& scratch, NetValue value) {
    const std::size_t size = encoded_size(scratch, value, &write_net_value);
    const std::uint64_t hash = fnv1a(scratch.bytes());
    return {.value = std::move(value), .size = size, .hash = hash};
}

}  // namespace

PreparedBody prepare_body(const BodyState& body) {
    ByteWriter scratch;
    return prepare_body_with(scratch, body);
}

PreparedValue prepare_value(NetValue value) {
    ByteWriter scratch;
    return prepare_value_with(scratch, std::move(value));
}

PreparedState prepare_state(ReplicatedState state) {
    PreparedState prepared;
    ByteWriter scratch;
    prepared.bodies.reserve(state.bodies.size());
    for (const BodyState& body : state.bodies) {
        prepared.bodies.push_back(prepare_body_with(scratch, body));
        prepared.encodes += 2;  // the shape, then the body with it
    }
    prepared.values.reserve(state.values.size());
    for (NetValue& value : state.values) {
        prepared.values.push_back(prepare_value_with(scratch, std::move(value)));
        ++prepared.encodes;
    }
    return prepared;
}

StateView whole_view(const PreparedState& state) {
    StateView view;
    for (const PreparedBody& body : state.bodies) {
        view.bodies.push_back(&body);
    }
    for (const PreparedValue& value : state.values) {
        view.values.push_back(&value);
    }
    return view;
}

// One entity of a view with what its keys need. `name` and `memory` point into the view and `memory_`.
struct DeltaEncoder::EntityPlan {
    std::string_view name;
    EntityMemory* memory = nullptr;  // none yet for an entity the client has nothing of
    const PreparedBody* body = nullptr;
    Need body_need = Need::Rest;
    bool with_shape = false;
    std::size_t first_value = 0;  // in Plans::values
    std::size_t value_count = 0;
    std::size_t cost = 0;  // bytes if listed
    bool needs = false;    // something of it has to be listed
    bool changed = false;  // new or changed: held back, the client's copy is older than the tick
    bool must = false;
};

struct DeltaEncoder::Plans {  // NOLINT(bugprone-exception-escape): an implicit container move may allocate
    std::vector<EntityPlan> entities;
    std::vector<std::pair<const PreparedValue*, Need>> values;  // of every entity, in turn
};

DeltaEncoder::Need DeltaEncoder::need_of(const Remembered* memory, std::uint64_t hash) {
    if (memory == nullptr) {
        return Need::New;
    }
    if (memory->hash != hash) {
        return Need::Changed;
    }
    return memory->unchanged < listed_unchanged_broadcasts ? Need::Guard : Need::Rest;
}

DeltaEncoder::Plans DeltaEncoder::plan(const StateView& view, const SendContext& context, bool full) {
    Plans plans;
    plans.entities.reserve(view.bodies.size() + memory_.size());
    plans.values.reserve(view.values.size());
    std::size_t body_index = 0;
    std::size_t value_index = 0;
    // Walks the memory beside the view: both are in name order. It never passes an equal name (names may repeat).
    auto known = memory_.begin();
    const auto fresh = [](Need need) { return need == Need::New || need == Need::Changed; };
    while (body_index < view.bodies.size() || value_index < view.values.size()) {
        // The next entity name in order across both sorted lists.
        const bool take_body = body_index < view.bodies.size() &&
                               (value_index >= view.values.size() ||
                                view.bodies[body_index]->wire.name <= view.values[value_index]->value.entity);
        EntityPlan entity;
        entity.name = take_body ? view.bodies[body_index]->wire.name : view.values[value_index]->value.entity;
        while (known != memory_.end() && known->first < entity.name) {
            ++known;
        }
        if (known != memory_.end() && known->first == entity.name) {
            entity.memory = &known->second;
        }
        const Remembered* body_memory =
            entity.memory != nullptr && entity.memory->body.has_value() ? &*entity.memory->body : nullptr;
        if (body_index < view.bodies.size() && view.bodies[body_index]->wire.name == entity.name) {
            entity.body = view.bodies[body_index++];
            entity.body_need = full ? Need::New : need_of(body_memory, entity.body->hash);
            entity.with_shape = full || body_memory == nullptr || body_memory->shape_hash != entity.body->shape_hash;
            if (entity.body_need != Need::Rest) {
                entity.needs = true;
                entity.cost += entity.body->size + (entity.with_shape ? entity.body->shape_size : 0);
            }
            entity.changed = fresh(entity.body_need);
        }
        entity.first_value = plans.values.size();
        std::size_t slot = 0;
        while (value_index < view.values.size() && view.values[value_index]->value.entity == entity.name) {
            const PreparedValue* value = view.values[value_index++];
            const Remembered* memory = nullptr;
            if (entity.memory != nullptr) {
                const auto& held = entity.memory->values;
                while (slot < held.size() && held[slot].first < value->value.id) {
                    ++slot;
                }
                if (slot < held.size() && held[slot].first == value->value.id) {
                    memory = &held[slot].second;
                }
            }
            const Need need = full ? Need::New : need_of(memory, value->hash);
            plans.values.emplace_back(value, need);
            ++entity.value_count;
            if (need != Need::Rest) {
                entity.needs = true;
                entity.cost += value->size;
            }
            entity.changed = entity.changed || fresh(need);
        }
        entity.must = full || entity.memory == nullptr || context.must.contains(entity.name);
        plans.entities.push_back(entity);
    }
    return plans;
}

std::vector<bool> DeltaEncoder::choose(const Plans& plans, const SendContext& context, EncodedState& encoded) {
    std::vector<bool> listed(plans.entities.size(), false);
    ByteWriter scratch;
    std::size_t used = 0;
    for (const auto& [key, left] : removals_) {
        used += encoded_size(scratch, key, &write_removed_key);
        ++encoded.encodes;
    }
    std::vector<std::pair<std::size_t, float>> waiting;
    for (std::size_t index = 0; index < plans.entities.size(); ++index) {
        const EntityPlan& entity = plans.entities[index];
        if (!entity.needs) {
            continue;
        }
        if (entity.must) {
            listed[index] = true;
            used += entity.cost;
            continue;
        }
        float gain = 1.0F;
        if (context.viewer.has_value() && context.positions != nullptr) {
            if (const auto at = context.positions->find(entity.name); at != context.positions->end()) {
                gain = 1.0F / (1.0F + (distance(*context.viewer, at->second) / priority_distance));
            }
        }
        // Not `must`, so the client has something of it and there is a memory.
        float& priority = entity.memory->priority;
        priority += gain;
        waiting.emplace_back(index, priority);
    }
    // Every changed entity that waits costs its tag in `deferred`: counted first, given back when listed.
    const auto tag_cost = [&](std::size_t index) {
        const EntityPlan& entity = plans.entities[index];
        if (!entity.changed) {
            return std::size_t{0};
        }
        ++encoded.encodes;
        return encoded_size(scratch, name_tag(entity.name), &write_tag);
    };
    for (const auto& [index, priority] : waiting) {
        used += tag_cost(index);
    }
    // Highest priority first; equal ones by name (the plans are in name order).
    std::ranges::sort(waiting, [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    for (std::size_t rank = 0; rank < waiting.size(); ++rank) {
        const std::size_t index = waiting[rank].first;
        const std::size_t after = used + plans.entities[index].cost - tag_cost(index);
        if (rank > 0 && after > context.budget) {
            break;
        }
        listed[index] = true;
        used = after;
    }
    return listed;
}

void DeltaEncoder::update(Remembered& slot, Need need, bool listed, std::uint64_t hash, std::uint64_t shape_hash) {
    slot.seen = broadcasts_;
    if (need == Need::Rest || (need == Need::Guard && listed)) {
        ++slot.unchanged;
    } else if (listed && (need == Need::Changed || need == Need::New)) {
        roster_ ^= slot.hash ^ hash;
        slot.hash = hash;
        slot.shape_hash = shape_hash;
        slot.unchanged = 0;
    }
}

void DeltaEncoder::commit(const Plans& plans, const EntityPlan& entity, bool listed, EncodedState& encoded) {
    EntityMemory* memory = entity.memory;
    if (memory == nullptr) {
        // The client has nothing of it, so it is listed (an entity new to the client must arrive).
        if (!listed) {
            return;
        }
        ++name_searches_;
        memory = &memory_.try_emplace(std::string(entity.name)).first->second;
    }
    const auto removal = [&entity](RemovedKey::Kind kind, const std::string& id) {
        return RemovedKey{.kind = kind, .entity = std::string(entity.name), .id = id};
    };
    if (listed) {
        memory->priority = 0.0F;
        if (!removals_.empty()) {
            removals_.erase(removal(RemovedKey::Kind::Entity, ""));
        }
    } else if (entity.changed) {
        encoded.lists.deferred.push_back(name_tag(entity.name));
    }
    if (entity.body != nullptr) {
        if (listed && entity.body_need != Need::Rest) {
            SentBody sent = entity.body->wire;
            if (!entity.with_shape) {
                sent.shape.reset();
            }
            encoded.lists.bodies.push_back(std::move(sent));
            if (!removals_.empty()) {
                removals_.erase(removal(RemovedKey::Kind::Body, ""));
            }
        }
        if (memory->body.has_value()) {
            update(*memory->body, entity.body_need, listed, entity.body->hash, entity.body->shape_hash);
        } else if (listed) {
            roster_ ^= entity.body->hash;
            memory->body =
                Remembered{.hash = entity.body->hash, .shape_hash = entity.body->shape_hash, .seen = broadcasts_};
        }
    }
    std::size_t slot = 0;
    for (std::size_t index = entity.first_value; index < entity.first_value + entity.value_count; ++index) {
        const auto& [value, need] = plans.values[index];
        const std::string& id = value->value.id;
        if (listed && need != Need::Rest) {
            encoded.lists.values.push_back(value->value);
            if (!removals_.empty()) {
                removals_.erase(removal(RemovedKey::Kind::Value, id));
            }
        }
        while (slot < memory->values.size() && memory->values[slot].first < id) {
            ++slot;
        }
        if (slot < memory->values.size() && memory->values[slot].first == id) {
            update(memory->values[slot].second, need, listed, value->hash, 0);
        } else if (listed) {
            roster_ ^= value->hash;
            memory->values.emplace(memory->values.begin() + static_cast<std::ptrdiff_t>(slot), id,
                                   Remembered{.hash = value->hash, .seen = broadcasts_});
        }
    }
}

void DeltaEncoder::forget_gone_keys() {
    std::vector<RemovedKey> gone;
    for (auto it = memory_.begin(); it != memory_.end();) {
        EntityMemory& memory = it->second;
        const std::size_t first_gone = gone.size();
        if (memory.body.has_value() && memory.body->seen != broadcasts_) {
            roster_ ^= memory.body->hash;
            gone.push_back({.kind = RemovedKey::Kind::Body, .entity = it->first, .id = ""});
            memory.body.reset();
        }
        std::erase_if(memory.values, [this, &gone, &it](const auto& entry) {
            if (entry.second.seen == broadcasts_) {
                return false;
            }
            roster_ ^= entry.second.hash;
            gone.push_back({.kind = RemovedKey::Kind::Value, .entity = it->first, .id = entry.first});
            return true;
        });
        if (memory.body.has_value() || !memory.values.empty()) {
            ++it;
            continue;
        }
        // An entity with nothing left is removed as a whole (one name instead of one per key).
        for (std::size_t index = first_gone; index < gone.size(); ++index) {
            gone[index].kind = RemovedKey::Kind::Entity;
            gone[index].id.clear();
        }
        it = memory_.erase(it);
    }
    for (RemovedKey& key : gone) {
        removals_.insert_or_assign(std::move(key), listed_unchanged_broadcasts + 1);
    }
}

EncodedState DeltaEncoder::encode(const StateView& view, const SendContext& context) {
    const bool full = force_full_ || broadcasts_ == 0;
    force_full_ = false;
    ++broadcasts_;
    if (full) {
        memory_.clear();
        removals_.clear();
        roster_ = 0;
    }
    EncodedState encoded;
    encoded.full = full;
    const Plans plans = plan(view, context, full);
    const std::vector<bool> listed = choose(plans, context, encoded);
    for (std::size_t index = 0; index < plans.entities.size(); ++index) {
        commit(plans, plans.entities[index], listed[index], encoded);
    }
    forget_gone_keys();
    for (auto it = removals_.begin(); it != removals_.end();) {
        encoded.lists.removed.push_back(it->first);
        it = --it->second == 0 ? removals_.erase(it) : std::next(it);
    }
    encoded.roster = fold(roster_);
    ByteWriter scratch;
    const auto add = [&encoded](std::size_t size) {
        encoded.bytes += size;
        ++encoded.encodes;
    };
    for (const SentBody& body : encoded.lists.bodies) {
        add(encoded_size(scratch, body, &write_sent_body));
    }
    for (const NetValue& value : encoded.lists.values) {
        add(encoded_size(scratch, value, &write_net_value));
    }
    for (const RemovedKey& key : encoded.lists.removed) {
        add(encoded_size(scratch, key, &write_removed_key));
    }
    for (const std::uint16_t tag : encoded.lists.deferred) {
        add(encoded_size(scratch, tag, &write_tag));
    }
    return encoded;
}

std::vector<StateLists> split_into_chunks(EncodedState encoded) {
    std::vector<StateLists> chunks;
    StateLists current;
    std::size_t used = 0;
    ByteWriter scratch;
    const auto make_room = [&](std::size_t size, bool body) {
        if (used > 0 && (used + size > max_state_payload_bytes ||
                         (body && current.bodies.size() >= max_bodies_per_state_message))) {
            chunks.push_back(std::move(current));
            current = {};
            used = 0;
        }
        used += size;
    };
    for (RemovedKey& key : encoded.lists.removed) {
        make_room(encoded_size(scratch, key, &write_removed_key), false);
        current.removed.push_back(std::move(key));
    }
    for (const std::uint16_t tag : encoded.lists.deferred) {
        make_room(encoded_size(scratch, tag, &write_tag), false);
        current.deferred.push_back(tag);
    }
    for (SentBody& body : encoded.lists.bodies) {
        make_room(encoded_size(scratch, body, &write_sent_body), true);
        current.bodies.push_back(std::move(body));
    }
    for (NetValue& value : encoded.lists.values) {
        make_room(encoded_size(scratch, value, &write_net_value), false);
        current.values.push_back(std::move(value));
    }
    chunks.push_back(std::move(current));
    return chunks;
}

void StateAssembler::remove(const RemovedKey& key) {
    if (key.kind == RemovedKey::Kind::Value) {
        if (const auto found = values_.find({key.entity, key.id}); found != values_.end()) {
            roster_ ^= found->second.second;
            values_.erase(found);
        }
        return;
    }
    if (const auto found = bodies_.find(key.entity); found != bodies_.end()) {
        roster_ ^= found->second.hash;
        bodies_.erase(found);
    }
    if (key.kind == RemovedKey::Kind::Entity) {
        auto it = values_.lower_bound({key.entity, ""});
        while (it != values_.end() && it->first.first == key.entity) {
            roster_ ^= it->second.second;
            it = values_.erase(it);
        }
    }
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
        remove(key);
    }
    bool complete = true;
    for (const SentBody& sent : received.lists.bodies) {
        const auto known = bodies_.find(sent.name);
        if (!sent.shape.has_value() && known == bodies_.end()) {
            complete = false;
            continue;
        }
        SentBody whole = sent;
        if (!whole.shape.has_value()) {
            whole.shape = known->second.shape;
        }
        const std::uint64_t hash = body_hash(whole);
        if (known != bodies_.end()) {
            roster_ ^= known->second.hash;
        }
        roster_ ^= hash;
        bodies_.insert_or_assign(
            sent.name, Held{.shape = *whole.shape, .state = dequantize_body(whole, *whole.shape), .hash = hash});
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
    const std::set<std::uint16_t> tags(received.lists.deferred.begin(), received.lists.deferred.end());
    assembled.state.bodies.reserve(bodies_.size());
    for (const auto& [name, held] : bodies_) {
        assembled.state.bodies.push_back(held.state);
        if (tags.contains(name_tag(name))) {
            assembled.stale.insert(name);
        }
    }
    assembled.state.values.reserve(values_.size());
    for (const auto& [key, entry] : values_) {
        assembled.state.values.push_back(entry.first);
        if (tags.contains(name_tag(key.first))) {
            assembled.stale.insert(key.first);
        }
    }
    return assembled;
}

void keep_own_stale(ReplicatedState& server, const ReplicatedState& own,
                    const std::set<std::string, std::less<>>& stale) {
    if (stale.empty()) {
        return;
    }
    std::set<std::string_view> mine;
    for (const BodyState& body : own.bodies) {
        if (stale.contains(body.name)) {
            mine.insert(body.name);
        }
    }
    for (const NetValue& value : own.values) {
        if (stale.contains(value.entity)) {
            mine.insert(value.entity);
        }
    }
    std::erase_if(server.bodies, [&mine](const BodyState& body) { return mine.contains(body.name); });
    std::erase_if(server.values, [&mine](const NetValue& value) { return mine.contains(value.entity); });
    for (const BodyState& body : own.bodies) {
        if (mine.contains(body.name)) {
            server.bodies.push_back(body);
        }
    }
    for (const NetValue& value : own.values) {
        if (mine.contains(value.entity)) {
            server.values.push_back(value);
        }
    }
    std::ranges::sort(server.bodies, {}, &BodyState::name);
    std::ranges::sort(server.values, {}, [](const NetValue& value) { return std::tie(value.entity, value.id); });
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
