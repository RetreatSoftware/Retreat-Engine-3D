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
    if (!is_finite(desc.shape_offset) || !is_finite(desc.position) || !is_finite(desc.rotation)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    if (find(desc.key).has_value()) {
        return std::unexpected(PhysicsError::DuplicateKey);
    }
    const Vec3 center = desc.position + rotate(desc.rotation, desc.shape_offset);
    if (desc.kind == BodyKind::Fixed) {
        // Copy on write: a copy of this store (a snapshot) keeps the list it had.
        if (statics_.use_count() > 1) {
            statics_ = std::make_shared<StaticSet>(*statics_);
        }
        const std::uint32_t index = statics_->add({.key = desc.key,
                                                   .shape = desc.shape,
                                                   .shape_offset = desc.shape_offset,
                                                   .center = center,
                                                   .rotation = desc.rotation,
                                                   .zone = desc.zone});
        return BodyId::fixed(index);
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
                     .center = center,
                     .rotation = desc.rotation,
                     .linear = {},
                     .asleep = false,
                     .alive = true};
    const std::size_t position = position_of(desc.key);
    sorted_.insert(sorted_.begin() + static_cast<std::ptrdiff_t>(position), slot);
    renumber_from(position);
    return moving_id(slot);
}

std::expected<void, PhysicsError> BodyStore::remove(BodyId id) {
    if (id.is_static()) {
        return std::unexpected(PhysicsError::StaticBody);
    }
    if (!is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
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
        return id.index() < statics_->size();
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

std::uint32_t BodyStore::rank_of(BodyId id) const {
    return id.is_static() ? statics_->rank(id.index()) : ranks_.at(id.index());
}

std::expected<void, PhysicsError> BodyStore::set_center(BodyId id, Vec3 center) {
    if (id.is_static()) {
        return std::unexpected(PhysicsError::StaticBody);
    }
    if (!is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    if (!is_finite(center)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    moving_[id.index()].center = center;
    moving_[id.index()].asleep = false;
    return {};
}

std::expected<void, PhysicsError> BodyStore::set_linear_velocity(BodyId id, Vec3 linear) {
    if (id.is_static()) {
        return std::unexpected(PhysicsError::StaticBody);
    }
    if (!is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    if (!is_finite(linear)) {
        return std::unexpected(PhysicsError::NonFinite);
    }
    moving_[id.index()].linear = linear;
    moving_[id.index()].asleep = false;
    return {};
}

std::expected<void, PhysicsError> BodyStore::set_asleep(BodyId id, bool asleep) {
    if (id.is_static()) {
        return std::unexpected(PhysicsError::StaticBody);
    }
    if (!is_live(id)) {
        return std::unexpected(PhysicsError::UnknownBody);
    }
    moving_[id.index()].asleep = asleep;
    return {};
}

void BodyStore::statics_overlapping(const Aabb& box, std::vector<BodyId>& out) const {
    std::vector<std::uint32_t> indices;
    statics_->overlapping(box, indices);
    for (const std::uint32_t index : indices) {
        out.push_back(BodyId::fixed(index));
    }
}

}  // namespace retreat::engine_physics
