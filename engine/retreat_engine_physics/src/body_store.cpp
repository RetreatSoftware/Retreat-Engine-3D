#include "retreat_engine_physics/body_store.hpp"

#include <algorithm>

#include "retreat_engine_physics/finite.hpp"
#include "static_set.hpp"

namespace retreat::engine_physics {

using coresdk_math::rotate;
using coresdk_math::Vec3;

BodyStore::BodyStore() : statics_(std::make_shared<StaticSet>()) {}

std::size_t BodyStore::position_of(const BodyKey& key) const {
    const auto found = std::ranges::lower_bound(
        sorted_, key, {}, [this](std::uint32_t slot) -> const BodyKey& { return moving_[slot].key; });
    return static_cast<std::size_t>(found - sorted_.begin());
}

void BodyStore::renumber_from(std::size_t position) {
    for (std::size_t i = position; i < sorted_.size(); ++i) {
        ranks_[sorted_[i]] = static_cast<std::uint32_t>(i);
    }
}

std::expected<BodyId, PhysicsError> BodyStore::add(const BodyDesc& desc) {
    if (desc.key.empty()) {
        return std::unexpected(PhysicsError::EmptyKey);
    }
    if (!is_valid(desc.shape)) {
        return std::unexpected(PhysicsError::InvalidShape);
    }
    if (!is_finite(desc.shape_offset) || !is_finite(desc.position) || !is_finite(desc.rotation) ||
        !is_finite(desc.friction) || !is_finite(desc.restitution)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    if (desc.friction < 0.0F || desc.restitution < 0.0F || desc.restitution > 1.0F) {
        return std::unexpected(PhysicsError::InvalidMaterial);
    }
    // Two finite parts can still add up to an infinite center, which would break the broad phase's sort.
    const Vec3 center = desc.position + rotate(desc.rotation, desc.shape_offset);
    if (!is_finite(center)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    if (find(desc.key).has_value()) {
        return std::unexpected(PhysicsError::DuplicateKey);
    }
    if (desc.kind == BodyKind::Fixed) {
        // Copy on write: a copy of this store (a snapshot) keeps the list it had.
        if (statics_.use_count() > 1) {
            statics_ = std::make_shared<StaticSet>(*statics_);
        }
        const std::uint32_t index = statics_->add({.key = desc.key,
                                                   .shape = desc.shape,
                                                   .shape_offset = desc.shape_offset,
                                                   .position = desc.position,
                                                   .center = center,
                                                   .rotation = desc.rotation,
                                                   .zone = desc.zone,
                                                   .friction = desc.friction,
                                                   .restitution = desc.restitution});
        return BodyId::fixed(index);
    }
    // A shape so small or large that its mass is not a number would poison the solver.
    const MassProperties mass = mass_of(desc.shape, desc.kind);
    if (!is_finite(mass.inverse_mass) || !is_finite(mass.inverse_inertia)) {
        return std::unexpected(PhysicsError::InvalidShape);
    }
    std::uint32_t slot = 0;
    if (free_.empty()) {
        slot = static_cast<std::uint32_t>(moving_.size());
        moving_.emplace_back();
        ranks_.push_back(0);
        generations_.push_back(0);
    } else {
        slot = free_.back();
        free_.pop_back();
    }
    moving_[slot] = {.key = desc.key,
                     .kind = desc.kind,
                     .shape = desc.shape,
                     .shape_offset = desc.shape_offset,
                     .position = desc.position,
                     .rotation = desc.rotation,
                     .linear = {},
                     .angular = {},
                     .mass = mass,
                     .friction = desc.friction,
                     .restitution = desc.restitution,
                     .sleep_time = 0.0F,
                     .asleep = false,
                     .intangible = false,
                     .alive = true};
    const std::size_t position = position_of(desc.key);
    sorted_.insert(sorted_.begin() + static_cast<std::ptrdiff_t>(position), slot);
    renumber_from(position);
    return moving_id(slot);
}

std::expected<void, PhysicsError> BodyStore::check_moving(BodyId id) const {
    if (id.is_static()) {
        return std::unexpected(PhysicsError::StaticBody);
    }
    if (!is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    return {};
}

std::expected<void, PhysicsError> BodyStore::remove(BodyId id) {
    if (const auto valid = check_moving(id); !valid) {
        return valid;
    }
    const std::size_t position = position_of(moving_[id.index()].key);
    sorted_.erase(sorted_.begin() + static_cast<std::ptrdiff_t>(position));
    renumber_from(position);
    moving_[id.index()] = MovingBody{};
    free_.push_back(id.index());
    ++generations_[id.index()];
    return {};
}

bool BodyStore::is_live(BodyId id) const {
    if (id.is_static()) {
        return id.index() < statics_->size() && !statics_->is_released(id.index());
    }
    return id.index() < moving_.size() && moving_[id.index()].alive && generations_[id.index()] == id.generation();
}

const MovingBody& BodyStore::moving(BodyId id) const {
    return moving_.at(id.index());
}

const StaticBody& BodyStore::static_body(BodyId id) const {
    return statics_->at(id.index());
}

std::size_t BodyStore::static_count() const {
    return statics_->size();
}

std::optional<BodyId> BodyStore::find(const BodyKey& key) const {
    const std::size_t position = position_of(key);
    if (position < sorted_.size() && moving_[sorted_[position]].key == key) {
        return moving_id(sorted_[position]);
    }
    std::uint32_t index = 0;
    if (statics_->find(key, index)) {
        return BodyId::fixed(index);
    }
    return std::nullopt;
}

// Merges the two key-sorted lists. Keys are unique across them.
void BodyStore::ids_in_key_order(std::vector<BodyId>& out) const {
    const std::span<const std::uint32_t> statics = statics_->in_key_order();
    std::size_t at_static = 0;
    for (const std::uint32_t slot : sorted_) {
        while (at_static < statics.size() && statics_->at(statics[at_static]).key < moving_[slot].key) {
            out.push_back(BodyId::fixed(statics[at_static]));
            ++at_static;
        }
        out.push_back(moving_id(slot));
    }
    for (; at_static < statics.size(); ++at_static) {
        out.push_back(BodyId::fixed(statics[at_static]));
    }
}

std::uint32_t BodyStore::rank_of(BodyId id) const {
    return id.is_static() ? statics_->rank(id.index()) : ranks_.at(id.index());
}

std::expected<void, PhysicsError> BodyStore::set_position(BodyId id, Vec3 position) {
    if (const auto valid = check_moving(id); !valid) {
        return valid;
    }
    const MovingBody& body = moving_[id.index()];
    if (!is_finite(position) || !is_finite(position + rotate(body.rotation, body.shape_offset))) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    moving_[id.index()].position = position;
    wake(id);
    return {};
}

std::expected<void, PhysicsError> BodyStore::set_linear_velocity(BodyId id, Vec3 linear) {
    if (const auto valid = check_moving(id); !valid) {
        return valid;
    }
    if (!is_finite(linear)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    moving_[id.index()].linear = linear;
    wake(id);
    return {};
}

std::expected<void, PhysicsError> BodyStore::set_angular_velocity(BodyId id, Vec3 angular) {
    if (const auto valid = check_moving(id); !valid) {
        return valid;
    }
    if (moving_[id.index()].kind == BodyKind::Character) {
        return std::unexpected(PhysicsError::RotationLocked);
    }
    if (!is_finite(angular)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    moving_[id.index()].angular = angular;
    wake(id);
    return {};
}

std::expected<void, PhysicsError> BodyStore::set_asleep(BodyId id, bool asleep) {
    if (const auto valid = check_moving(id); !valid) {
        return valid;
    }
    if (asleep) {
        moving_[id.index()].asleep = true;
    } else {
        wake(id);
    }
    return {};
}

std::expected<void, PhysicsError> BodyStore::write_motion(BodyId id, const Motion& motion) {
    if (const auto valid = check_moving(id); !valid) {
        return valid;
    }
    if (!is_finite(motion.position) || !is_finite(motion.rotation) || !is_finite(motion.linear) ||
        !is_finite(motion.angular) || !is_finite(motion.sleep_time)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    MovingBody& body = moving_[id.index()];
    body.position = motion.position;
    body.rotation = motion.rotation;
    body.linear = motion.linear;
    body.angular = body.kind == BodyKind::Character ? Vec3{} : motion.angular;
    body.sleep_time = motion.sleep_time;
    body.asleep = motion.asleep;
    return {};
}

void BodyStore::wake(BodyId id) {
    if (id.is_static() || !is_live(id)) {
        return;
    }
    moving_[id.index()].asleep = false;
    moving_[id.index()].sleep_time = 0.0F;
}

std::expected<void, PhysicsError> BodyStore::set_intangible(BodyId id, bool intangible) {
    if (!is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    if (!id.is_static()) {
        moving_[id.index()].intangible = intangible;
        return {};
    }
    write_static_flag(id.index(), static_state::intangible, intangible);
    return {};
}

bool BodyStore::is_intangible(BodyId id) const {
    if (id.is_static()) {
        return (static_flags(id) & static_state::intangible) != 0;
    }
    return moving_.at(id.index()).intangible;
}

std::expected<void, PhysicsError> BodyStore::check_static(BodyId id) const {
    if (!is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    if (!id.is_static()) {
        return std::unexpected(PhysicsError::MovingBody);
    }
    return {};
}

void BodyStore::write_static_flag(std::uint32_t index, std::uint8_t flag, bool set) {
    const auto found = std::ranges::lower_bound(flagged_statics_, index);
    const auto at = found - flagged_statics_.begin();
    const bool listed = found != flagged_statics_.end() && *found == index;
    const std::uint8_t before = listed ? flags_[static_cast<std::size_t>(at)] : std::uint8_t{0};
    const auto after = static_cast<std::uint8_t>(set ? before | flag : before & ~flag);
    if (listed && after == 0) {
        flagged_statics_.erase(found);
        flags_.erase(flags_.begin() + at);
    } else if (listed) {
        flags_[static_cast<std::size_t>(at)] = after;
    } else if (after != 0) {
        flagged_statics_.insert(found, index);
        flags_.insert(flags_.begin() + at, after);
    }
}

std::expected<void, PhysicsError> BodyStore::set_disabled(BodyId id, bool disabled) {
    if (const auto valid = check_static(id); !valid) {
        return valid;
    }
    write_static_flag(id.index(), static_state::disabled, disabled);
    return {};
}

std::expected<void, PhysicsError> BodyStore::retire(BodyId id) {
    if (const auto valid = check_static(id); !valid) {
        return valid;
    }
    write_static_flag(id.index(), static_state::retired, true);
    return {};
}

std::expected<void, PhysicsError> BodyStore::release(BodyId id) {
    if (const auto valid = check_static(id); !valid) {
        return valid;
    }
    if ((static_flags(id) & static_state::retired) == 0) {
        return std::unexpected(PhysicsError::NotRetired);
    }
    if (statics_.use_count() > 1) {
        statics_ = std::make_shared<StaticSet>(*statics_);
    }
    statics_->release(id.index());
    return {};
}

std::uint8_t BodyStore::static_flags(BodyId id) const {
    if (!id.is_static()) {
        return 0;
    }
    const auto found = std::ranges::lower_bound(flagged_statics_, id.index());
    if (found == flagged_statics_.end() || *found != id.index()) {
        return 0;
    }
    return flags_[static_cast<std::size_t>(found - flagged_statics_.begin())];
}

bool BodyStore::meets(BodyId a, BodyId b) const {
    if (a.is_static() && b.is_static()) {
        return false;
    }
    if (!a.is_static() && !b.is_static()) {
        return !moving_[a.index()].intangible && !moving_[b.index()].intangible;
    }
    // One moving, one static: the moving body's own flag does not matter, the static's state does.
    return static_flags(a.is_static() ? a : b) == 0;
}

FaceMask BodyStore::internal_faces(BodyId id) const {
    return statics_->internal_faces(id.index(), flagged_statics_);
}

void BodyStore::statics_overlapping(const Aabb& box, std::vector<BodyId>& out) const {
    std::vector<std::uint32_t> indices;
    statics_->overlapping(box, indices);
    for (const std::uint32_t index : indices) {
        out.push_back(BodyId::fixed(index));
    }
}

}  // namespace retreat::engine_physics
