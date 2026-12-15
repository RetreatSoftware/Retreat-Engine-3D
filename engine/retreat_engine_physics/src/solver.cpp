#include "solver.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

#include "ccd.hpp"
#include "retreat_coresdk_math/mat3.hpp"
#include "retreat_coresdk_math/quat.hpp"
#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_engine_physics/broad_phase.hpp"
#include "retreat_engine_physics/finite.hpp"
#include "retreat_engine_physics/tick.hpp"

namespace retreat::engine_physics {
namespace {

using coresdk_math::Mat3;
using coresdk_math::Quat;
using coresdk_math::Vec3;

constexpr float substep_seconds = tick_seconds / static_cast<float>(solver_substeps);
constexpr float two_pi = 6.28318530717959F;
// A contact normal with no more height than this is level: a wall's.
constexpr float level_normal = 0.01F;
// A contact normal this close to a box's axis is a face's; any other is an edge's or a corner's.
constexpr float face_normal = 0.999F;
// A character moving more than this share of its radius in a tick is fast (Rapier's threshold for its sweeps).
constexpr float fast_share_of_radius = 0.5F;

struct Softness {
    float bias_rate = 0.0F;
    float mass_scale = 0.0F;
    float impulse_scale = 0.0F;
};

constexpr Softness soft_contact() {
    const float omega = two_pi * contact_hertz;
    const float a1 = (2.0F * contact_damping_ratio) + (substep_seconds * omega);
    const float a2 = substep_seconds * omega * a1;
    const float a3 = 1.0F / (1.0F + a2);
    return {.bias_rate = omega / a1, .mass_scale = a2 * a3, .impulse_scale = a3};
}

// The solver's view of a body. All statics share one entry with zero mass.
struct State {
    Vec3 linear;
    Vec3 angular;
    Vec3 delta_position;
    Quat delta_rotation;
    float inverse_mass = 0.0F;
    Mat3 inverse_inertia;  // world space, at the start of the tick
    bool gravity = false;
};

struct Point {
    Vec3 anchor_a;  // from A's center at the start of the tick
    Vec3 anchor_b;
    float base_separation = 0.0F;
    float normal_mass = 0.0F;
    std::array<float, 2> tangent_mass{};
    float approach_speed = 0.0F;  // normal velocity before the step (negative when closing), for restitution
    float normal_impulse = 0.0F;
    float max_normal_impulse = 0.0F;
    std::array<float, 2> tangent_impulse{};
};

struct Constraint {
    std::size_t a = 0;  // state index
    std::size_t b = 0;
    std::size_t contact = 0;
    Vec3 normal;
    std::array<Vec3, 2> tangent;
    float friction = 0.0F;
    float restitution = 0.0F;
    int count = 0;
    std::array<Point, max_contact_points> points{};
};

[[nodiscard]] float effective_mass(const State& a, const State& b, const Point& point, Vec3 direction) {
    const Vec3 ra = cross(point.anchor_a, direction);
    const Vec3 rb = cross(point.anchor_b, direction);
    const float k = a.inverse_mass + b.inverse_mass + dot(ra, a.inverse_inertia * ra) + dot(rb, b.inverse_inertia * rb);
    return k > 0.0F ? 1.0F / k : 0.0F;
}

void apply(State& a, State& b, const Point& point, Vec3 impulse) {
    // A side without mass is never written: the entry all statics share is read by every island, and
    // infinity times its zero mass would leave NaN there.
    if (a.inverse_mass > 0.0F) {
        a.linear -= impulse * a.inverse_mass;
        a.angular -= a.inverse_inertia * cross(point.anchor_a, impulse);
    }
    if (b.inverse_mass > 0.0F) {
        b.linear += impulse * b.inverse_mass;
        b.angular += b.inverse_inertia * cross(point.anchor_b, impulse);
    }
}

[[nodiscard]] Vec3 relative_velocity(const State& a, const State& b, const Point& point) {
    return b.linear + cross(b.angular, point.anchor_b) - a.linear - cross(a.angular, point.anchor_a);
}

void solve_normals(Constraint& c, State& a, State& b, bool use_bias) {
    constexpr Softness soft = soft_contact();
    for (int i = 0; i < c.count; ++i) {
        Point& point = c.points[static_cast<std::size_t>(i)];
        const Vec3 moved = (b.delta_position - a.delta_position) +
                           (rotate(b.delta_rotation, point.anchor_b) - point.anchor_b) -
                           (rotate(a.delta_rotation, point.anchor_a) - point.anchor_a);
        const float separation = point.base_separation + dot(moved, c.normal);
        float bias = 0.0F;
        float mass_scale = 1.0F;
        float impulse_scale = 0.0F;
        if (separation > 0.0F) {
            bias = separation / substep_seconds;  // speculative: may close the gap, not cross it
        } else if (use_bias) {
            bias = coresdk_math::max_of(soft.mass_scale * soft.bias_rate * separation, -max_push_speed);
            mass_scale = soft.mass_scale;
            impulse_scale = soft.impulse_scale;
        }
        const float velocity = dot(relative_velocity(a, b, point), c.normal);
        const float wanted =
            (-point.normal_mass * ((mass_scale * velocity) + bias)) - (impulse_scale * point.normal_impulse);
        const float total = coresdk_math::max_of(point.normal_impulse + wanted, 0.0F);
        const float lambda = total - point.normal_impulse;
        point.normal_impulse = total;
        point.max_normal_impulse = coresdk_math::max_of(point.max_normal_impulse, total);
        apply(a, b, point, c.normal * lambda);
    }
}

// Coulomb friction: the two tangent impulses are clamped together, to a circle.
void solve_friction(Constraint& c, State& a, State& b) {
    for (int i = 0; i < c.count; ++i) {
        Point& point = c.points[static_cast<std::size_t>(i)];
        const Vec3 velocity = relative_velocity(a, b, point);
        std::array<float, 2> wanted{};
        for (std::size_t t = 0; t < 2; ++t) {
            wanted[t] = point.tangent_impulse[t] - (point.tangent_mass[t] * dot(velocity, c.tangent[t]));
        }
        const float limit = c.friction * point.normal_impulse;
        const float size = std::sqrt((wanted[0] * wanted[0]) + (wanted[1] * wanted[1]));
        if (size > limit) {
            const float scale = size > 0.0F ? limit / size : 0.0F;
            wanted[0] *= scale;
            wanted[1] *= scale;
        }
        const Vec3 impulse = (c.tangent[0] * (wanted[0] - point.tangent_impulse[0])) +
                             (c.tangent[1] * (wanted[1] - point.tangent_impulse[1]));
        point.tangent_impulse = wanted;
        apply(a, b, point, impulse);
    }
}

void warm_start(const Constraint& c, State& a, State& b) {
    for (int i = 0; i < c.count; ++i) {
        const Point& point = c.points[static_cast<std::size_t>(i)];
        apply(a, b, point,
              (c.normal * point.normal_impulse) + (c.tangent[0] * point.tangent_impulse[0]) +
                  (c.tangent[1] * point.tangent_impulse[1]));
    }
}

// Sends a point that hit fast enough away at `restitution` times its approach speed. The extra impulse is
// not stored for warm starting: replaying a bounce next tick would add energy.
void bounce(const Constraint& c, State& a, State& b) {
    if (c.restitution <= 0.0F) {
        return;
    }
    for (int i = 0; i < c.count; ++i) {
        const Point& point = c.points[static_cast<std::size_t>(i)];
        if (point.approach_speed > -restitution_speed_threshold || point.max_normal_impulse <= 0.0F) {
            continue;
        }
        const float velocity = dot(relative_velocity(a, b, point), c.normal);
        const float wanted = -point.normal_mass * (velocity + (c.restitution * point.approach_speed));
        const float total = coresdk_math::max_of(point.normal_impulse + wanted, 0.0F);
        apply(a, b, point, c.normal * (total - point.normal_impulse));
    }
}

// `velocity` no longer than `limit`. Scaled by the largest component first: squaring a huge speed
// overflows, and the body would stop instead of moving at the limit.
[[nodiscard]] Vec3 limited(Vec3 velocity, float limit) {
    const float largest =
        coresdk_math::max_of(coresdk_math::abs_of(velocity.x),
                             coresdk_math::max_of(coresdk_math::abs_of(velocity.y), coresdk_math::abs_of(velocity.z)));
    if (largest <= limit * 0.5F) {
        return velocity;  // the length is at most sqrt(3) times the largest component
    }
    const Vec3 direction = velocity * (1.0F / largest);
    const float size = length(direction);
    return size * largest > limit ? direction * (limit / size) : velocity;
}

[[nodiscard]] std::vector<State> make_states(const BodyStore& store) {
    const auto bodies = store.moving_slots();
    std::vector<State> states(bodies.size() + 1);  // the last one stands for every static
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const MovingBody& body = bodies[i];
        if (!body.alive || body.asleep) {
            continue;
        }
        State& state = states[i];
        state.linear = limited(body.linear, max_linear_speed);  // before the first solve, not only after
        state.angular = limited(body.angular, max_angular_speed);
        state.inverse_mass = body.mass.inverse_mass;
        state.inverse_inertia = coresdk_math::rotate_diagonal(body.rotation, body.mass.inverse_inertia);
        state.gravity = body.kind == BodyKind::Dynamic;
    }
    return states;
}

struct Surface {
    Vec3 center;
    float friction = 0.0F;
    float restitution = 0.0F;
    bool character = false;
};

[[nodiscard]] Surface surface_of(const BodyStore& store, BodyId id) {
    if (id.is_static()) {
        const StaticBody& body = store.static_body(id);
        return {.center = body.center, .friction = body.friction, .restitution = body.restitution, .character = false};
    }
    const MovingBody& body = store.moving(id);
    return {.center = body.center(),
            .friction = body.friction,
            .restitution = body.restitution,
            .character = body.kind == BodyKind::Character};
}

[[nodiscard]] Constraint prepare(const BodyStore& store, const Contact& contact, std::size_t index,
                                 std::span<const State> states) {
    const Surface first = surface_of(store, contact.first);
    const Surface second = surface_of(store, contact.second);
    Constraint c;
    c.a = contact.first.index();
    c.b = contact.second.is_static() ? states.size() - 1 : contact.second.index();
    c.contact = index;
    c.normal = contact.normal;
    // A tangent basis that depends only on the normal.
    const Vec3 n = contact.normal;
    constexpr float inverse_sqrt3 = std::numbers::inv_sqrt3_v<float>;
    const Vec3 seed = coresdk_math::abs_of(n.x) > inverse_sqrt3 ? Vec3{n.y, -n.x, 0.0F} : Vec3{0.0F, n.z, -n.y};
    c.tangent[0] = normalize_or(seed, {1.0F, 0.0F, 0.0F});
    c.tangent[1] = cross(n, c.tangent[0]);
    c.friction = first.character || second.character ? 0.0F : (first.friction + second.friction) * 0.5F;
    c.restitution = (first.restitution + second.restitution) * 0.5F;
    c.count = contact.count;
    for (int i = 0; i < contact.count; ++i) {
        const CachedPoint& cached = contact.points[static_cast<std::size_t>(i)];
        Point& point = c.points[static_cast<std::size_t>(i)];
        point.anchor_a = cached.point.position - first.center;
        point.anchor_b = cached.point.position - second.center;
        point.base_separation = cached.point.separation;
        point.normal_mass = effective_mass(states[c.a], states[c.b], point, n);
        for (std::size_t t = 0; t < 2; ++t) {
            point.tangent_mass[t] = effective_mass(states[c.a], states[c.b], point, c.tangent[t]);
        }
        point.approach_speed = dot(relative_velocity(states[c.a], states[c.b], point), n);
        point.normal_impulse = cached.normal_impulse;
        point.tangent_impulse = {dot(cached.friction_impulse, c.tangent[0]),
                                 dot(cached.friction_impulse, c.tangent[1])};
    }
    return c;
}

[[nodiscard]] bool is_awake(const BodyStore& store, BodyId id) {
    return !id.is_static() && !store.moving(id).asleep;
}

// Whether a normal in a box's own frame is (nearly) that of one of its faces.
[[nodiscard]] bool is_face_direction(Vec3 local) {
    using coresdk_math::abs_of;
    using coresdk_math::max_of;
    return max_of(abs_of(local.x), max_of(abs_of(local.y), abs_of(local.z))) > face_normal;
}

// True for a speculative contact of a walking character with the rounded edge of a box below it (the contact pushes
// up as well as aside) that is still farther than the base contact margin. Such a contact is not solved: its flat
// plane at the nearest point is stricter than the edge, so it would turn the character up and slow it before the
// stepping ever saw the riser. The frozen Rust build (Rapier: prediction distance 0.02 m, continuous collision only
// for a body moving more than half its radius a tick) has no contact there either. Faces and level contacts (walls),
// and every contact of a faster character (a dash, a shove), are solved.
[[nodiscard]] bool passes_over(const BodyStore& store, const Contact& contact, std::span<const State> states) {
    const bool first_is_static = contact.first.is_static();
    if (first_is_static == contact.second.is_static()) {
        return false;
    }
    const BodyId moving = first_is_static ? contact.second : contact.first;
    const BodyId fixed = first_is_static ? contact.first : contact.second;
    const MovingBody& body = store.moving(moving);
    // The contact's normal points from its first body to its second.
    const float upwards = first_is_static ? contact.normal.y : -contact.normal.y;
    const StaticBody& target = store.static_body(fixed);
    if (body.kind != BodyKind::Character || target.shape.type != ShapeType::Cuboid || !(upwards > level_normal) ||
        is_face_direction(coresdk_math::inverse_rotate(target.rotation, contact.normal))) {
        return false;
    }
    if (length(states[moving.index()].linear) * tick_seconds > body.shape.radius * fast_share_of_radius) {
        return false;
    }
    const float margin = BroadPhaseSettings{}.contact_margin;
    for (int i = 0; i < contact.count; ++i) {
        if (!(contact.points[static_cast<std::size_t>(i)].point.separation > margin)) {
            return false;
        }
    }
    return true;
}

void forget_impulses(Contact& contact) {
    for (int i = 0; i < contact.count; ++i) {
        CachedPoint& cached = contact.points[static_cast<std::size_t>(i)];
        cached.normal_impulse = 0.0F;
        cached.friction_impulse = {};
    }
}

void run_substeps(std::vector<State>& states, std::vector<Constraint>& constraints) {
    for (int substep = 0; substep < solver_substeps; ++substep) {
        for (State& state : states) {
            if (state.gravity) {
                state.linear.y += gravity_y * substep_seconds;
            }
        }
        for (const Constraint& c : constraints) {
            warm_start(c, states[c.a], states[c.b]);
        }
        for (Constraint& c : constraints) {
            solve_normals(c, states[c.a], states[c.b], true);
            solve_friction(c, states[c.a], states[c.b]);
        }
        for (State& state : states) {
            state.linear = limited(state.linear, max_linear_speed);
            state.angular = limited(state.angular, max_angular_speed);
            state.delta_position += state.linear * substep_seconds;
            state.delta_rotation = integrate(state.delta_rotation, state.angular, substep_seconds);
        }
        for (Constraint& c : constraints) {
            solve_normals(c, states[c.a], states[c.b], false);
            solve_friction(c, states[c.a], states[c.b]);
        }
    }
    for (const Constraint& c : constraints) {
        bounce(c, states[c.a], states[c.b]);
    }
    for (State& state : states) {
        state.linear = limited(state.linear, max_linear_speed);
        state.angular = limited(state.angular, max_angular_speed);
    }
}

// Continuous collision for characters (the Rust build's `enable_ccd`). Speculative contacts only cover the
// distance a body's speed at the start of the tick reaches; a character pushed much faster than that within the
// tick could pass a thin wall. Such a character (and only such) is swept against the statics and loses the motion that
// would carry it into one; the next tick has a contact there. Its velocity is kept.
void stop_fast_characters(const BodyStore& store, std::vector<State>& states) {
    const BroadPhaseSettings settings;
    const auto bodies = store.moving_slots();
    for (std::size_t slot = 0; slot < bodies.size(); ++slot) {
        const MovingBody& body = bodies[slot];
        if (!body.alive || body.asleep || body.kind != BodyKind::Character) {
            continue;
        }
        const float covered = settings.contact_margin +
                              coresdk_math::min_of(length(body.linear) * tick_seconds, settings.max_speed_margin);
        Vec3& travel = states[slot].delta_position;
        if (!is_finite(travel) || length(travel) <= covered) {
            continue;
        }
        travel = travel_stopped_by_statics(store, body, travel);
    }
}

[[nodiscard]] bool is_finite_state(const State& state) {
    return is_finite(state.linear) && is_finite(state.angular) && is_finite(state.delta_position) &&
           is_finite(state.delta_rotation);
}

// The motion of `body` after the tick. A character never turns, so its rotation keeps its bits.
[[nodiscard]] Motion moved(const MovingBody& body, const State& state) {
    Motion motion{.position = body.position,
                  .rotation = body.rotation,
                  .linear = state.linear,
                  .angular = state.angular,
                  .sleep_time = body.sleep_time,
                  .asleep = false};
    if (body.kind != BodyKind::Character) {
        motion.rotation = normalize(state.delta_rotation * body.rotation);
    }
    // Move the center, then find the origin under the new rotation (equal to moving the origin when the
    // shape has no offset).
    motion.position = body.position + state.delta_position +
                      (rotate(body.rotation, body.shape_offset) - rotate(motion.rotation, body.shape_offset));
    return motion;
}

}  // namespace

SolveResult solve(BodyStore& store, std::span<Contact> contacts, std::span<const std::uint32_t> roots) {
    std::vector<State> states = make_states(store);
    std::vector<Constraint> constraints;
    constraints.reserve(contacts.size());
    for (std::size_t index = 0; index < contacts.size(); ++index) {
        Contact& contact = contacts[index];
        // Islands are awake or asleep as a whole, so the second body of an awake first one is awake or static.
        if (is_awake(store, contact.first) || is_awake(store, contact.second)) {
            if (passes_over(store, contact, states)) {
                forget_impulses(contact);
                continue;
            }
            constraints.push_back(prepare(store, contact, index, states));
        }
    }
    run_substeps(states, constraints);
    stop_fast_characters(store, states);

    const auto bodies = store.moving_slots();
    std::vector<bool> broken(bodies.size(), false);
    std::vector<Motion> motions(bodies.size());
    for (std::size_t slot = 0; slot < bodies.size(); ++slot) {
        if (bodies[slot].alive && !bodies[slot].asleep) {
            motions[slot] = moved(bodies[slot], states[slot]);
            if (!is_finite_state(states[slot]) || !is_finite(motions[slot].position) ||
                !is_finite(motions[slot].rotation)) {
                broken[roots[slot]] = true;
            }
        }
    }

    SolveResult result;
    result.constraints = static_cast<std::uint32_t>(constraints.size());
    for (const Constraint& c : constraints) {
        Contact& contact = contacts[c.contact];
        const bool clear = broken[roots[contact.first.index()]];
        for (int i = 0; i < c.count; ++i) {
            const Point& point = c.points[static_cast<std::size_t>(i)];
            CachedPoint& cached = contact.points[static_cast<std::size_t>(i)];
            cached.normal_impulse = clear ? 0.0F : point.normal_impulse;
            cached.friction_impulse =
                clear ? Vec3{} : (c.tangent[0] * point.tangent_impulse[0]) + (c.tangent[1] * point.tangent_impulse[1]);
        }
    }
    for (std::uint32_t slot = 0; slot < bodies.size(); ++slot) {
        const MovingBody& body = bodies[slot];
        if (!body.alive || body.asleep) {
            continue;
        }
        Motion motion = motions[slot];
        if (broken[roots[slot]]) {
            motion = {.position = body.position,
                      .rotation = body.rotation,
                      .linear = {},
                      .angular = {},
                      .sleep_time = 0.0F,
                      .asleep = false};
            result.not_finite.push_back(slot);
        }
        // Finite by the check above, and the body is live: cannot fail.
        [[maybe_unused]] const auto written = store.write_motion(store.moving_id(slot), motion);
    }
    return result;
}

}  // namespace retreat::engine_physics
