// Sequential impulses with soft contacts and substeps (the "soft step" of Box2D v3, TGS Soft).

#include <array>
#include <numbers>

#include "retreat_engine_physics_spike/world.hpp"

namespace retreat::physics {
namespace {

constexpr float substep_seconds = tick_seconds / static_cast<float>(substeps);
constexpr float contact_hertz = 30.0F;
constexpr float contact_damping = 10.0F;
constexpr float max_push_speed = 3.0F;
constexpr float friction = 0.5F;  // Rapier's default
constexpr float two_pi = 6.28318530717959F;

struct Softness {
    float bias_rate = 0;
    float mass_scale = 0;
    float impulse_scale = 0;
};

Softness make_softness() {
    const float omega = two_pi * contact_hertz;
    const float a1 = (2.0F * contact_damping) + (substep_seconds * omega);
    const float a2 = substep_seconds * omega * a1;
    const float a3 = 1.0F / (1.0F + a2);
    return {.bias_rate = omega / a1, .mass_scale = a2 * a3, .impulse_scale = a3};
}

// The solver's view of a body. Statics are one shared entry with zero mass.
struct State {
    Vec3 linear;
    Vec3 angular;
    Vec3 delta_position;
    Quat delta_rotation;
    float inverse_mass = 0;
    Mat3 inverse_inertia;
    bool gravity = false;
};

struct Point {
    Vec3 anchor_a;  // from A's center at the start of the tick
    Vec3 anchor_b;
    float base_separation = 0;
    float normal_mass = 0;
    std::array<float, 2> tangent_mass{};
};

struct Constraint {
    std::size_t a = 0;
    std::size_t b = 0;
    std::size_t contact = 0;
    std::array<Vec3, 2> tangent;
    float friction_coefficient = 0;
    std::array<Point, max_contact_points> points;
    std::array<float, max_contact_points> normal_impulse{};
    std::array<std::array<float, 2>, max_contact_points> tangent_impulse{};
};

float effective_mass(const State& a, const State& b, Vec3 anchor_a, Vec3 anchor_b, Vec3 direction) {
    const Vec3 ra = cross(anchor_a, direction);
    const Vec3 rb = cross(anchor_b, direction);
    const float k = a.inverse_mass + b.inverse_mass + dot(ra, a.inverse_inertia * ra) + dot(rb, b.inverse_inertia * rb);
    return k > 0.0F ? 1.0F / k : 0.0F;
}

void apply(State& a, State& b, const Point& point, Vec3 impulse) {
    a.linear -= impulse * a.inverse_mass;
    a.angular -= a.inverse_inertia * cross(point.anchor_a, impulse);
    b.linear += impulse * b.inverse_mass;
    b.angular += b.inverse_inertia * cross(point.anchor_b, impulse);
}

Vec3 relative_velocity(const State& a, const State& b, const Point& point) {
    return b.linear + cross(b.angular, point.anchor_b) - a.linear - cross(a.angular, point.anchor_a);
}

void solve_constraint(Constraint& c, const Contact& contact, std::vector<State>& states, const Softness& soft,
                      bool use_bias) {
    State& a = states[c.a];
    State& b = states[c.b];
    for (int i = 0; i < contact.count; ++i) {
        const Point& point = c.points[i];
        const Vec3 moved = (b.delta_position - a.delta_position) +
                           (rotate(b.delta_rotation, point.anchor_b) - point.anchor_b) -
                           (rotate(a.delta_rotation, point.anchor_a) - point.anchor_a);
        const float separation = point.base_separation + dot(moved, contact.normal);
        float bias = 0;
        float mass_scale = 1;
        float impulse_scale = 0;
        if (separation > 0.0F) {
            bias = separation / substep_seconds;  // speculative: may close the gap, not cross it
        } else if (use_bias) {
            bias = max_of(soft.mass_scale * soft.bias_rate * separation, -max_push_speed);
            mass_scale = soft.mass_scale;
            impulse_scale = soft.impulse_scale;
        }
        const float velocity = dot(relative_velocity(a, b, point), contact.normal);
        float lambda = (-point.normal_mass * ((mass_scale * velocity) + bias)) - (impulse_scale * c.normal_impulse[i]);
        const float total = max_of(c.normal_impulse[i] + lambda, 0.0F);
        lambda = total - c.normal_impulse[i];
        c.normal_impulse[i] = total;
        apply(a, b, point, contact.normal * lambda);
    }
    for (int i = 0; i < contact.count; ++i) {
        const Point& point = c.points[i];
        const Vec3 velocity = relative_velocity(a, b, point);
        std::array<float, 2> wanted{};
        for (int t = 0; t < 2; ++t) {
            wanted[t] = c.tangent_impulse[i][t] - (point.tangent_mass[t] * dot(velocity, c.tangent[t]));
        }
        const float limit = c.friction_coefficient * c.normal_impulse[i];
        const float size = std::sqrt((wanted[0] * wanted[0]) + (wanted[1] * wanted[1]));
        if (size > limit) {
            const float scale = size > 0.0F ? limit / size : 0.0F;
            wanted[0] *= scale;
            wanted[1] *= scale;
        }
        const Vec3 impulse = (c.tangent[0] * (wanted[0] - c.tangent_impulse[i][0])) +
                             (c.tangent[1] * (wanted[1] - c.tangent_impulse[i][1]));
        c.tangent_impulse[i][0] = wanted[0];
        c.tangent_impulse[i][1] = wanted[1];
        apply(a, b, point, impulse);
    }
}

}  // namespace

void World::solve() {
    const std::size_t fixed = bodies_.size();  // the shared static state
    std::vector<State> states(bodies_.size() + 1);
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        const MovingBody& body = bodies_[i];
        if (!body.alive || body.asleep) {
            continue;
        }
        State& s = states[i];
        s.linear = body.linear;
        s.angular = body.angular;
        s.inverse_mass = body.inverse_mass;
        s.inverse_inertia = rotate_diagonal(body.rotation, body.inverse_inertia);
        s.gravity = body.kind == BodyKind::Dynamic;
    }

    std::vector<Constraint> constraints;
    constraints.reserve(contacts_.size());
    for (std::size_t index = 0; index < contacts_.size(); ++index) {
        const Contact& contact = contacts_[index];
        const bool b_static = is_static_id(contact.b);
        if (bodies_[contact.a].asleep) {
            continue;  // sleeping islands are not solved (a whole island is awake or asleep)
        }
        Constraint c;
        c.a = contact.a;
        c.b = b_static ? fixed : contact.b;
        c.contact = index;
        const Vec3 n = contact.normal;
        // A tangent basis that depends only on the normal.
        const Vec3 seed =
            std::fabs(n.x) > std::numbers::inv_sqrt3_v<float> ? Vec3{n.y, -n.x, 0.0F} : Vec3{0.0F, n.z, -n.y};
        c.tangent[0] = normalize_or(seed, {1.0F, 0.0F, 0.0F});
        c.tangent[1] = cross(n, c.tangent[0]);
        const bool character = bodies_[contact.a].kind == BodyKind::Character ||
                               (!b_static && bodies_[contact.b].kind == BodyKind::Character);
        c.friction_coefficient = character ? 0.0F : friction;
        const Vec3 center_a = bodies_[contact.a].center;
        const Vec3 center_b = b_static ? (*statics_)[contact.b & ~static_bit].center : bodies_[contact.b].center;
        for (int i = 0; i < contact.count; ++i) {
            const CachedPoint& cached = contact.points[i];
            Point& point = c.points[i];
            point.anchor_a = cached.position - center_a;
            point.anchor_b = cached.position - center_b;
            point.base_separation = cached.separation;
            point.normal_mass = effective_mass(states[c.a], states[c.b], point.anchor_a, point.anchor_b, n);
            for (int t = 0; t < 2; ++t) {
                point.tangent_mass[t] =
                    effective_mass(states[c.a], states[c.b], point.anchor_a, point.anchor_b, c.tangent[t]);
            }
            c.normal_impulse[i] = cached.normal_impulse;
            c.tangent_impulse[i][0] = dot(cached.friction_impulse, c.tangent[0]);
            c.tangent_impulse[i][1] = dot(cached.friction_impulse, c.tangent[1]);
        }
        constraints.push_back(c);
    }

    const Softness soft = make_softness();
    for (int substep = 0; substep < substeps; ++substep) {
        for (std::size_t i = 0; i < bodies_.size(); ++i) {
            if (states[i].gravity) {
                states[i].linear.y += gravity_y * substep_seconds;
            }
        }
        for (const Constraint& c : constraints) {
            const Contact& contact = contacts_[c.contact];
            for (int i = 0; i < contact.count; ++i) {
                const Vec3 impulse = (contact.normal * c.normal_impulse[i]) + (c.tangent[0] * c.tangent_impulse[i][0]) +
                                     (c.tangent[1] * c.tangent_impulse[i][1]);
                apply(states[c.a], states[c.b], c.points[i], impulse);
            }
        }
        for (Constraint& c : constraints) {
            solve_constraint(c, contacts_[c.contact], states, soft, true);
        }
        for (std::size_t i = 0; i < bodies_.size(); ++i) {
            State& s = states[i];
            s.delta_position += s.linear * substep_seconds;
            s.delta_rotation = integrate(s.delta_rotation, s.angular, substep_seconds);
        }
        for (Constraint& c : constraints) {
            solve_constraint(c, contacts_[c.contact], states, soft, false);
        }
    }

    for (const Constraint& c : constraints) {
        Contact& contact = contacts_[c.contact];
        for (int i = 0; i < contact.count; ++i) {
            contact.points[i].normal_impulse = c.normal_impulse[i];
            contact.points[i].friction_impulse =
                (c.tangent[0] * c.tangent_impulse[i][0]) + (c.tangent[1] * c.tangent_impulse[i][1]);
        }
    }
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        MovingBody& body = bodies_[i];
        if (!body.alive || body.asleep) {
            continue;
        }
        body.linear = states[i].linear;
        body.angular = states[i].angular;
        body.center += states[i].delta_position;
        if (body.kind != BodyKind::Character) {
            body.rotation = normalize(states[i].delta_rotation * body.rotation);
        }
    }
}

}  // namespace retreat::physics
