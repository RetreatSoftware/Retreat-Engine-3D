#include "retreat_engine_physics_spike/world.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <print>

namespace retreat::physics {
namespace {

constexpr float contact_margin = 0.02F;
constexpr float max_margin = 4.0F;
constexpr float sleep_linear = 0.05F;
constexpr float sleep_angular = 0.1F;
constexpr float sleep_after = 0.5F;
constexpr float pi = std::numbers::pi_v<float>;

// Mass and inverse diagonal inertia at density 1 (Rapier's default).
void set_mass(MovingBody& body) {
    const Shape& s = body.shape;
    float mass = 0;
    Vec3 inertia;
    if (s.type == ShapeType::Cuboid) {
        const Vec3 h = s.half;
        mass = 8.0F * h.x * h.y * h.z;
        const float third = mass / 3.0F;
        inertia = {third * ((h.y * h.y) + (h.z * h.z)), third * ((h.x * h.x) + (h.z * h.z)),
                   third * ((h.x * h.x) + (h.y * h.y))};
    } else if (s.type == ShapeType::Ball) {
        mass = (4.0F / 3.0F) * pi * s.radius * s.radius * s.radius;
        const float i = 0.4F * mass * s.radius * s.radius;
        inertia = {i, i, i};
    } else {
        const float r = s.radius;
        const float h = 2.0F * s.half_height;
        const float cylinder = pi * r * r * h;
        const float caps = (4.0F / 3.0F) * pi * r * r * r;
        mass = cylinder + caps;
        const float along = (cylinder * 0.5F * r * r) + (caps * 0.4F * r * r);
        const float across = (cylinder * ((h * h / 12.0F) + (r * r / 4.0F))) +
                             (caps * ((0.4F * r * r) + (h * h / 4.0F) + (3.0F * h * r / 8.0F)));
        inertia = {across, along, across};
    }
    body.inverse_mass = 1.0F / mass;
    // A character's rotation is locked.
    body.inverse_inertia =
        body.kind == BodyKind::Character ? Vec3{} : Vec3{1.0F / inertia.x, 1.0F / inertia.y, 1.0F / inertia.z};
}

}  // namespace

World::World() : statics_(std::make_shared<std::vector<StaticBody>>()) {}

BodyId World::add(const BodyDesc& desc) {
    const Vec3 center = desc.position + rotate(desc.rotation, desc.shape_offset);
    if (desc.kind == BodyKind::Fixed) {
        // Copy on write, so snapshots sharing the old list keep it.
        statics_ = std::make_shared<std::vector<StaticBody>>(*statics_);
        statics_->push_back({.name = desc.name,
                             .shape = desc.shape,
                             .center = center,
                             .shape_offset = desc.shape_offset,
                             .rotation = desc.rotation});
        return static_bit | static_cast<BodyId>(statics_->size() - 1);
    }
    BodyId id = 0;
    if (free_.empty()) {
        id = static_cast<BodyId>(bodies_.size());
        bodies_.emplace_back();
    } else {
        id = free_.back();
        free_.pop_back();
    }
    MovingBody& body = bodies_[id];
    body = MovingBody{};
    body.name = desc.name;
    body.kind = desc.kind;
    body.shape = desc.shape;
    body.shape_offset = desc.shape_offset;
    body.center = center;
    body.rotation = desc.rotation;
    body.alive = true;
    set_mass(body);
    return id;
}

void World::wake_neighbours(BodyId id) {
    for (const Contact& contact : contacts_) {
        for (const BodyId other : {contact.a, contact.b}) {
            if ((contact.a == id || contact.b == id) && !is_static_id(other)) {
                bodies_[other].asleep = false;
                bodies_[other].sleep_time = 0;
            }
        }
    }
    std::erase_if(contacts_, [id](const Contact& c) { return c.a == id || c.b == id; });
}

void World::remove(BodyId id) {
    if (is_static_id(id) || id >= bodies_.size() || !bodies_[id].alive) {
        return;
    }
    wake_neighbours(id);
    bodies_[id] = MovingBody{};
    free_.push_back(id);
}

Vec3 World::position(BodyId id) const {
    const MovingBody& body = bodies_[id];
    return body.center - rotate(body.rotation, body.shape_offset);
}

void World::set_velocity(BodyId id, Vec3 linear) {
    bodies_[id].linear = linear;
    bodies_[id].asleep = false;
    bodies_[id].sleep_time = 0;
}

void World::set_angular_velocity(BodyId id, Vec3 angular) {
    bodies_[id].angular = angular;
    bodies_[id].asleep = false;
    bodies_[id].sleep_time = 0;
}

void World::teleport(BodyId id, Vec3 position) {
    // What rested on it must not stay asleep in mid-air.
    wake_neighbours(id);
    MovingBody& body = bodies_[id];
    body.center = position + rotate(body.rotation, body.shape_offset);
    body.linear = {};
    body.angular = {};
    body.ground = {};
    body.asleep = false;
    body.sleep_time = 0;
}

void World::set_stepping(BodyId id, Stepping stepping) {
    bodies_[id].stepping = stepping;
}

Placed World::placed(BodyId id) const {
    if (is_static_id(id)) {
        const StaticBody& body = (*statics_)[id & ~static_bit];
        return {.shape = body.shape, .center = body.center, .rotation = body.rotation};
    }
    const MovingBody& body = bodies_[id];
    return {.shape = body.shape, .center = body.center, .rotation = body.rotation};
}

void World::find_contacts() {
    // Broad phase: sort by low x, sweep. Stateless, so a snapshot needs nothing from it.
    struct Entry {
        Aabb box;
        BodyId id = 0;
        bool active = false;  // an awake moving body
    };
    std::vector<Entry> entries;
    entries.reserve(bodies_.size() + statics_->size());
    const auto active_body = [this](BodyId id) { return !is_static_id(id) && !bodies_[id].asleep; };
    for (BodyId id = 0; id < bodies_.size(); ++id) {
        const MovingBody& body = bodies_[id];
        if (!body.alive) {
            continue;
        }
        Aabb box = bounds_of(body.shape, body.center, body.rotation);
        const float grow =
            contact_margin + (body.asleep ? 0.0F : min_of(length(body.linear) * tick_seconds, max_margin));
        box.low = box.low - Vec3{grow, grow, grow};
        box.high = box.high + Vec3{grow, grow, grow};
        entries.push_back({.box = box, .id = id, .active = !body.asleep});
    }
    for (std::size_t i = 0; i < statics_->size(); ++i) {
        const StaticBody& body = (*statics_)[i];
        entries.push_back({.box = bounds_of(body.shape, body.center, body.rotation),
                           .id = static_bit | static_cast<BodyId>(i),
                           .active = false});
    }
    std::ranges::sort(entries, [](const Entry& l, const Entry& r) {
        return l.box.low.x != r.box.low.x ? l.box.low.x < r.box.low.x : l.id < r.id;
    });
    std::vector<std::pair<BodyId, BodyId>> pairs;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const Entry& first = entries[i];
        for (std::size_t j = i + 1; j < entries.size() && entries[j].box.low.x <= first.box.high.x; ++j) {
            const Entry& second = entries[j];
            if ((first.active || second.active) && overlaps(first.box, second.box)) {
                pairs.emplace_back(first.id < second.id ? first.id : second.id,
                                   first.id < second.id ? second.id : first.id);
            }
        }
    }
    // Solve order is the id order, whatever the broad phase found first.
    std::ranges::sort(pairs);
    stats_.pairs = static_cast<int>(pairs.size());

    const auto key_of = [](const Contact& c) { return std::pair<BodyId, BodyId>{c.a, c.b}; };
    std::vector<Contact> next;
    next.reserve(contacts_.size() + 8);
    for (const auto& [a, b] : pairs) {
        const auto old = std::ranges::lower_bound(contacts_, std::pair<BodyId, BodyId>{a, b}, {}, key_of);
        const bool known = old != contacts_.end() && old->a == a && old->b == b;
        const Vec3 relative =
            (is_static_id(a) ? Vec3{} : bodies_[a].linear) - (is_static_id(b) ? Vec3{} : bodies_[b].linear);
        const float margin = contact_margin + min_of(length(relative) * tick_seconds, max_margin);
        Manifold manifold;
        if (!collide(placed(a), placed(b), margin, known ? old->axis : no_axis, manifold)) {
            continue;
        }
        Contact contact;
        contact.a = a;
        contact.b = b;
        contact.normal = manifold.normal;
        contact.axis = manifold.axis;
        contact.count = manifold.count;
        for (int i = 0; i < manifold.count; ++i) {
            const ContactPoint& point = manifold.points[static_cast<std::size_t>(i)];
            CachedPoint& cached = contact.points[i];
            cached = {.position = point.position,
                      .separation = point.separation,
                      .feature = point.feature,
                      .normal_impulse = 0.0F,
                      .friction_impulse = {}};
            if (!known) {
                continue;
            }
            for (int k = 0; k < old->count; ++k) {
                if (old->points[k].feature == point.feature) {
                    cached.normal_impulse = old->points[k].normal_impulse;
                    cached.friction_impulse = old->points[k].friction_impulse;
                }
            }
        }
        next.push_back(contact);
    }
    // Contacts between sleeping bodies are not recomputed; keep them to wake their island.
    for (const Contact& contact : contacts_) {
        if (!active_body(contact.a) && !active_body(contact.b)) {
            next.push_back(contact);
        }
    }
    std::ranges::sort(next, [](const Contact& l, const Contact& r) {
        return std::pair<BodyId, BodyId>{l.a, l.b} < std::pair<BodyId, BodyId>{r.a, r.b};
    });
    contacts_ = std::move(next);
    stats_.contacts = static_cast<int>(contacts_.size());
}

namespace {

BodyId find_root(std::vector<BodyId>& parent, BodyId id) {
    while (parent[id] != id) {
        parent[id] = parent[parent[id]];
        id = parent[id];
    }
    return id;
}

}  // namespace

// Islands: moving bodies joined by contacts. The lowest id is the root.
static std::vector<BodyId> islands_of(const std::vector<Contact>& contacts, std::size_t body_count) {
    std::vector<BodyId> parent(body_count);
    for (BodyId id = 0; id < body_count; ++id) {
        parent[id] = id;
    }
    for (const Contact& contact : contacts) {
        if (is_static_id(contact.b)) {
            continue;
        }
        const BodyId a = find_root(parent, contact.a);
        const BodyId b = find_root(parent, contact.b);
        parent[a > b ? a : b] = a > b ? b : a;
    }
    for (BodyId id = 0; id < body_count; ++id) {
        parent[id] = find_root(parent, id);
    }
    return parent;
}

void World::wake_islands() {
    const std::vector<BodyId> island = islands_of(contacts_, bodies_.size());
    std::vector<bool> awake(bodies_.size(), false);
    for (BodyId id = 0; id < bodies_.size(); ++id) {
        if (bodies_[id].alive && !bodies_[id].asleep) {
            awake[island[id]] = true;
        }
    }
    for (BodyId id = 0; id < bodies_.size(); ++id) {
        if (bodies_[id].asleep && awake[island[id]]) {
            bodies_[id].asleep = false;
            bodies_[id].sleep_time = 0;
        }
    }
}

void World::update_sleep() {
    const std::vector<BodyId> island = islands_of(contacts_, bodies_.size());
    std::vector<bool> may_sleep(bodies_.size(), true);
    stats_.awake = 0;
    for (BodyId id = 0; id < bodies_.size(); ++id) {
        MovingBody& body = bodies_[id];
        if (!body.alive || body.asleep) {
            continue;
        }
        const bool still = body.kind == BodyKind::Dynamic &&
                           length_squared(body.linear) < sleep_linear * sleep_linear &&
                           length_squared(body.angular) < sleep_angular * sleep_angular;
        body.sleep_time = still ? body.sleep_time + tick_seconds : 0.0F;
        if (body.sleep_time < sleep_after) {
            may_sleep[island[id]] = false;
        }
    }
    for (BodyId id = 0; id < bodies_.size(); ++id) {
        MovingBody& body = bodies_[id];
        if (!body.alive || body.asleep) {
            continue;
        }
        if (may_sleep[island[id]]) {
            body.asleep = true;
            body.linear = {};
            body.angular = {};
        } else {
            ++stats_.awake;
        }
    }
}

void World::step() {
    find_contacts();
    wake_islands();
    solve();
    // A NaN would hash differently on each target and spread silently.
    for (const MovingBody& body : bodies_) {
        const float sum = body.center.x + body.center.y + body.center.z + body.rotation.w + body.linear.x +
                          body.linear.y + body.linear.z;
        if (body.alive && !std::isfinite(sum)) {
            std::println(stderr, "physics: body `{}` is not finite after a step", body.name);
            std::abort();
        }
    }
    update_sleep();
}

}  // namespace retreat::physics
