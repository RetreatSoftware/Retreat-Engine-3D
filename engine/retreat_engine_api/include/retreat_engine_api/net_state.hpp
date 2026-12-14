// Components that are simulation state shared between machines: health, cooldowns, a match score (port of
// `net_state.rs`). A module makes a component part of the shared simulation by listing its fields once and
// registering it, on server and clients alike:
//
//     struct Health {
//         std::uint32_t points = 0;
//         static constexpr NetStateInfo net{.id = "health.points"};
//         static void net_fields(auto& self, auto&& field) {
//             field("points", self.points);
//         }
//     };
//     register_net_state<Health>(app.world());
//
// The engine then captures it with every rollback snapshot and restores it when a client rewinds; the server sends
// it to every client, and a client whose prediction differs takes the server's value and replays (it creates an
// entity it lacks, with just the name and the synced components, and removes what the server no longer has); it is
// part of `state.hash`.
//
// Rules (breaking one makes clients disagree with the server):
//  - The entity has a unique Name from the moment it is spawned; the name is its identity on every machine. It
//    needs no physics body.
//  - Change synced components only in commands or FixedUpdate systems, from other synced state, physics state,
//    SimulationRng and FixedTime. Anything else that carries over between ticks is not rewound.
//  - A synced component holds no Entity (ids differ between machines): store a name or client id.
//  - Iterate with for_each_named_in_name_order where order matters.
//  - Never despawn a synced entity: add RemoveNetEntity (retired.hpp) and skip entities with RetiredEntity.
//  - Add a PhysicsBody in the same spawn as the entity, not to an older entity.
//  - Keep each component small: with the entity name it must stay under max_module_state_bytes.
//
// Field types: bool, fixed-width integers, float, enums, std::string, Vec3, Quat, a struct with its own net_fields
// (no `net` needed: a value nested in a component), and std::optional, std::pair and std::vector of these. A tag
// (empty struct) needs no net_fields. The default comparison is exact (the encoded bits); give
// `bool net_matches(const T& server) const` for floats derived from physics.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/vec3.hpp"
#include "retreat_engine_api/byte_io.hpp"
#include "retreat_engine_api/rollback.hpp"
#include "retreat_engine_api/world.hpp"

namespace retreat::engine_api {

// Names a synced component type on the wire. Bump `version` when the fields change: a client refuses a value with
// another version.
struct NetStateInfo {
    std::string_view id;  // unique and greppable, `module.thing`
    std::uint8_t version = 1;
};

// Largest encoded value of one component.
inline constexpr std::size_t max_module_state_bytes = 1024;

namespace detail {

template <class T>
struct IsOptional : std::false_type {};
template <class T>
struct IsOptional<std::optional<T>> : std::true_type {};
template <class T>
struct IsVector : std::false_type {};
template <class T>
struct IsVector<std::vector<T>> : std::true_type {};
template <class T>
struct IsPair : std::false_type {};
template <class A, class B>
struct IsPair<std::pair<A, B>> : std::true_type {};

// A struct that lists its fields: a whole component, or a value nested inside one.
template <class T>
concept HasNetFields = requires(T& value) { T::net_fields(value, [](std::string_view, auto&) {}); };

template <class T>
void write_field(ByteWriter& writer, const T& value) {
    if constexpr (std::is_same_v<T, bool>) {
        writer.write_bool(value);
    } else if constexpr (std::is_enum_v<T>) {
        write_field(writer, static_cast<std::underlying_type_t<T>>(value));
    } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
        writer.write_i64(value);
    } else if constexpr (std::is_integral_v<T>) {
        writer.write_u64(value);
    } else if constexpr (std::is_same_v<T, float>) {
        writer.write_f32(value);
    } else if constexpr (std::is_same_v<T, std::string>) {
        writer.write_string(value);
    } else if constexpr (std::is_same_v<T, coresdk_math::Vec3>) {
        writer.write_f32(value.x);
        writer.write_f32(value.y);
        writer.write_f32(value.z);
    } else if constexpr (std::is_same_v<T, coresdk_math::Quat>) {
        writer.write_f32(value.x);
        writer.write_f32(value.y);
        writer.write_f32(value.z);
        writer.write_f32(value.w);
    } else if constexpr (IsOptional<T>::value) {
        writer.write_bool(value.has_value());
        if (value.has_value()) {
            write_field(writer, *value);
        }
    } else if constexpr (IsPair<T>::value) {
        write_field(writer, value.first);
        write_field(writer, value.second);
    } else if constexpr (HasNetFields<T>) {
        T::net_fields(value, [&writer](std::string_view, const auto& field) { write_field(writer, field); });
    } else {
        static_assert(IsVector<T>::value, "this field type cannot be replicated: see net_state.hpp");
        writer.write_u64(value.size());
        for (const auto& item : value) {
            write_field(writer, static_cast<const typename T::value_type&>(item));
        }
    }
}

template <class T>
void read_field(ByteReader& reader, std::string_view name, T& value) {
    if constexpr (std::is_same_v<T, bool>) {
        value = reader.read_bool(name);
    } else if constexpr (std::is_enum_v<T>) {
        std::underlying_type_t<T> raw{};
        read_field(reader, name, raw);
        value = static_cast<T>(raw);
    } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
        const std::int64_t wide = reader.read_i64(name);
        value = static_cast<T>(wide);
        if (static_cast<std::int64_t>(value) != wide) {
            reader.fail(name, "out of range");
        }
    } else if constexpr (std::is_integral_v<T>) {
        const std::uint64_t wide = reader.read_u64(name);
        value = static_cast<T>(wide);
        if (static_cast<std::uint64_t>(value) != wide) {
            reader.fail(name, "out of range");
        }
    } else if constexpr (std::is_same_v<T, float>) {
        value = reader.read_f32(name);
    } else if constexpr (std::is_same_v<T, std::string>) {
        value = reader.read_string(name, max_module_state_bytes);
    } else if constexpr (std::is_same_v<T, coresdk_math::Vec3>) {
        read_field(reader, name, value.x);
        read_field(reader, name, value.y);
        read_field(reader, name, value.z);
    } else if constexpr (std::is_same_v<T, coresdk_math::Quat>) {
        read_field(reader, name, value.x);
        read_field(reader, name, value.y);
        read_field(reader, name, value.z);
        read_field(reader, name, value.w);
    } else if constexpr (IsOptional<T>::value) {
        value.reset();
        if (reader.read_bool(name)) {
            typename T::value_type item{};
            read_field(reader, name, item);
            value = std::move(item);
        }
    } else if constexpr (IsPair<T>::value) {
        read_field(reader, name, value.first);
        read_field(reader, name, value.second);
    } else if constexpr (HasNetFields<T>) {
        T::net_fields(value, [&reader](std::string_view nested, auto& field) { read_field(reader, nested, field); });
    } else {
        static_assert(IsVector<T>::value, "this field type cannot be replicated: see net_state.hpp");
        const std::size_t count = reader.read_count(name, max_module_state_bytes);
        value.clear();
        for (std::size_t index = 0; index < count && reader.ok(); ++index) {
            typename T::value_type item{};
            read_field(reader, name, item);
            value.push_back(std::move(item));
        }
    }
}

}  // namespace detail

template <class T>
[[nodiscard]] std::vector<std::uint8_t> encode_net_state(const T& value) {
    ByteWriter writer;
    if constexpr (!std::is_empty_v<T>) {
        T::net_fields(value, [&writer](std::string_view, const auto& field) { detail::write_field(writer, field); });
    }
    return writer.take();
}

// Empty when the bytes are damaged, short or longer than the value.
template <class T>
[[nodiscard]] std::optional<T> decode_net_state(std::span<const std::uint8_t> bytes) {
    ByteReader reader(bytes);
    T value{};
    if constexpr (!std::is_empty_v<T>) {
        T::net_fields(value,
                      [&reader](std::string_view name, auto& field) { detail::read_field(reader, name, field); });
    }
    if (!reader.finish().has_value()) {
        return std::nullopt;
    }
    return value;
}

// The type-erased operations of one registered component.
struct NetStateType {
    std::string id;
    std::uint8_t version = 1;
    const void* type = nullptr;  // identifies T, to catch two types registered with one id
    // Every entity that has the component, in storage order.
    std::vector<Entity> (*entities)(World&) = nullptr;
    // The entity's encoded value; empty when it has none.
    std::optional<std::vector<std::uint8_t>> (*read)(World&, Entity) = nullptr;
    // Sets the value from bytes (adds or replaces only when it differs); false when the bytes are not a value.
    bool (*write)(World&, Entity, std::span<const std::uint8_t>) = nullptr;
    void (*remove)(World&, Entity) = nullptr;
    bool (*decodes)(std::span<const std::uint8_t>) = nullptr;
    // Whether two encoded values count as the same.
    bool (*matches)(std::span<const std::uint8_t>, std::span<const std::uint8_t>) = nullptr;
};

// A resource: every registered type by id, so every machine walks them in the same order.
struct NetStateRegistry {  // NOLINT(bugprone-exception-escape): the implicit move of std::map may allocate
    std::map<std::string, NetStateType, std::less<>> by_id;

    [[nodiscard]] const NetStateType* find(std::string_view id) const;
};

// One entity's value of one type, keyed by the entity's name (what goes on the wire and into `state.hash`).
struct NetValue {
    std::string entity;
    std::string id;
    std::uint8_t version = 1;
    std::vector<std::uint8_t> data;

    [[nodiscard]] bool operator==(const NetValue&) const = default;
};

// Every registered value of every named, live (not retired) entity, sorted by (entity name, id). A value larger than
// max_module_state_bytes is included: a sender must refuse it.
[[nodiscard]] std::vector<NetValue> read_net_values(World& world);

// Every entity that has any registered component (retired ones too), sorted by entity bits: what a rollback
// snapshot remembers, so a restore can tell the entities created since.
[[nodiscard]] std::vector<Entity> net_state_holders(World& world);

// On a replicated entity, on the server: its replicated components are sent only to this client (a player's bag or
// balance), and other clients never create the entity. Not replicated itself; when a player's connection changes, the
// module that owns the entity updates the client id. Bodies are never private.
struct NetPrivateTo {
    std::uint32_t client_id = 0;
};

// Removes every registered component from the entity.
void remove_net_states(World& world, Entity entity);

// Used by register_net_state. FatalError when the id is not one word or is taken by another type.
void add_net_state(World& world, const NetStateType& type);

namespace detail {

template <class T>
struct NetStateOf {
    static constexpr char type_tag = 0;

    static std::vector<Entity> entities(World& world) {
        return world.holders_of<T>();
    }
    static std::optional<std::vector<std::uint8_t>> read(World& world, Entity entity) {
        if (!world.has<T>(entity)) {
            return std::nullopt;
        }
        if constexpr (std::is_empty_v<T>) {
            return std::vector<std::uint8_t>{};
        } else {
            return encode_net_state(world.get<T>(entity));
        }
    }
    static bool write(World& world, Entity entity, std::span<const std::uint8_t> bytes) {
        const std::optional<T> value = decode_net_state<T>(bytes);
        if (!value.has_value()) {
            return false;
        }
        if constexpr (std::is_empty_v<T>) {
            world.add<T>(entity);
        } else {
            const T* current = world.try_get<const T>(entity);
            if (current == nullptr || encode_net_state(*current) != encode_net_state(*value)) {
                world.add<T>(entity, *value);
            }
        }
        return true;
    }
    static void remove(World& world, Entity entity) {
        world.remove<T>(entity);
    }
    static bool decodes(std::span<const std::uint8_t> bytes) {
        return decode_net_state<T>(bytes).has_value();
    }
    static bool matches(std::span<const std::uint8_t> predicted, std::span<const std::uint8_t> server) {
        if (std::ranges::equal(predicted, server)) {
            return true;
        }
        if constexpr (requires(const T& value) { value.net_matches(value); }) {
            const std::optional<T> mine = decode_net_state<T>(predicted);
            const std::optional<T> theirs = decode_net_state<T>(server);
            return mine.has_value() && theirs.has_value() && mine->net_matches(*theirs);
        } else {
            return false;
        }
    }
};

}  // namespace detail

// Makes `T` rolled back and replicated. Registering the same type again does nothing. Call it on the server and on
// every client.
template <class T>
void register_net_state(World& world) {
    using Of = detail::NetStateOf<T>;
    add_net_state(world, {.id = std::string(T::net.id),
                          .version = T::net.version,
                          .type = &Of::type_tag,
                          .entities = &Of::entities,
                          .read = &Of::read,
                          .write = &Of::write,
                          .remove = &Of::remove,
                          .decodes = &Of::decodes,
                          .matches = &Of::matches});
    register_rollback_component<T>(world, T::net.id);
}

}  // namespace retreat::engine_api
