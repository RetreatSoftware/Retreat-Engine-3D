#include "retreat_engine_physics_app/pose_history.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "retreat_coresdk_math/scalar.hpp"
#include "retreat_coresdk_math/trig.hpp"
#include "retreat_engine_physics/finite.hpp"

namespace retreat::engine_physics_app {

using coresdk_math::Quat;
using coresdk_math::Vec3;

namespace {

// Rounding room added to a near-only reach (metres, plus a relative part).
constexpr float near_reach_slack = 1e-3F;
constexpr float near_reach_relative_slack = 1e-5F;

[[nodiscard]] float record_reach(const PastBody& body) {
    if (!body.description.has_value()) {
        return 0.0F;
    }
    const engine_api::PhysicsShape& shape = body.description->shape;
    float radius = 0.0F;
    switch (shape.type) {
        case engine_api::PhysicsShapeType::Cuboid:
            radius = coresdk_math::length(shape.half_extents);
            break;
        case engine_api::PhysicsShapeType::Ball:
            radius = shape.radius;
            break;
        case engine_api::PhysicsShapeType::Capsule:
            radius = shape.half_height + shape.radius;
            break;
    }
    return radius + coresdk_math::length(body.description->shape_offset);
}

}  // namespace

Quat slerp_rotation(Quat from, Quat to, float fraction) {
    float cosine = (from.x * to.x) + (from.y * to.y) + (from.z * to.z) + (from.w * to.w);
    if (cosine < 0.0F) {
        to = {-to.x, -to.y, -to.z, -to.w};
        cosine = -cosine;
    }
    float a = 1.0F - fraction;
    float b = fraction;
    // Close rotations: a normalized linear blend (the sine below would be near zero).
    if (cosine < 1.0F - 1e-6F) {
        const float angle = coresdk_math::arccosine(cosine);
        const float sine = coresdk_math::sine(angle);
        a = coresdk_math::sine((1.0F - fraction) * angle) / sine;
        b = coresdk_math::sine(fraction * angle) / sine;
    }
    return coresdk_math::normalize(
        {(from.x * a) + (to.x * b), (from.y * a) + (to.y * b), (from.z * a) + (to.z * b), (from.w * a) + (to.w * b)});
}

void PoseHistory::record(std::uint64_t tick, PastBodies bodies, std::uint64_t depth, HeldNames held) {
    for (const std::string& name : held) {
        bodies.erase(name);
    }
    const bool in_order = !newest().has_value() || tick > *newest();
    if (in_order) {
        note_anchors(tick, bodies);
    }
    ticks_.insert_or_assign(tick, std::move(bodies));
    if (held.empty()) {
        held_.erase(tick);
    } else {
        held_.insert_or_assign(tick, std::move(held));
    }
    const std::uint64_t last = ticks_.rbegin()->first;
    const std::uint64_t cut = last > depth ? last - depth : 0;
    ticks_.erase(ticks_.begin(), ticks_.lower_bound(cut));
    held_.erase(held_.begin(), held_.lower_bound(cut));
    if (!in_order) {
        // A tick recorded again or out of order: rebuilt, so anchors and steps never go stale.
        rebuild_anchors();
        return;
    }
    const std::uint64_t oldest = ticks_.begin()->first;
    steps_.erase(steps_.begin(), steps_.lower_bound(oldest));
    std::erase_if(anchors_, [oldest](const auto& one) { return one.second.tick < oldest; });
}

void PoseHistory::clear() {
    ticks_.clear();
    held_.clear();
    anchors_.clear();
    steps_.clear();
}

void PoseHistory::note_anchors(std::uint64_t tick, const PastBodies& recorded) {
    float longest = 0.0F;
    for (const auto& [name, body] : recorded) {
        const float reach = record_reach(body);
        const auto found = anchors_.find(name);
        if (found == anchors_.end()) {
            anchors_.emplace(name,
                             Anchor{.tick = tick, .translation = body.translation, .reach = reach, .jumped_at = {}});
            continue;
        }
        Anchor& anchor = found->second;
        const float step = coresdk_math::length(body.translation - anchor.translation);
        // False for a NaN step too.
        if (step <= max_ordinary_step) {
            longest = coresdk_math::max_of(longest, step);
        } else {
            anchor.jumped_at = tick;
        }
        anchor.tick = tick;
        anchor.translation = body.translation;
        anchor.reach = coresdk_math::max_of(anchor.reach, reach);
    }
    steps_.insert_or_assign(tick, longest);
}

void PoseHistory::rebuild_anchors() {
    anchors_.clear();
    steps_.clear();
    for (const auto& [tick, recorded] : ticks_) {
        note_anchors(tick, recorded);
    }
}

std::optional<std::uint64_t> PoseHistory::newest() const {
    return ticks_.empty() ? std::nullopt : std::optional<std::uint64_t>(ticks_.rbegin()->first);
}

bool PoseHistory::is_held(std::uint64_t tick, std::string_view name) const {
    const auto found = held_.find(tick);
    return found != held_.end() && found->second.contains(name);
}

std::optional<PoseHistory::View> PoseHistory::clamp_view(double view) const {
    if (ticks_.empty() || std::isnan(view)) {
        return std::nullopt;
    }
    const auto first = static_cast<double>(ticks_.begin()->first);
    const auto last = static_cast<double>(ticks_.rbegin()->first);
    const double clamped = std::clamp(view, first, last);
    // At least the first tick is at or before `clamped`.
    const auto above = ticks_.upper_bound(static_cast<std::uint64_t>(clamped));
    return View{.view = clamped, .before = std::prev(above)->first};
}

// Between its newest record at or before the view and its next record, skipping ticks where it was held back.
std::optional<PastBody> PoseHistory::pose_at(std::string_view name, const View& view) const {
    auto record = ticks_.find(view.before);
    while (!record->second.contains(name)) {
        if (!is_held(record->first, name) || record == ticks_.begin()) {
            return std::nullopt;
        }
        --record;
    }
    PastBody body = record->second.find(name)->second;
    for (auto later = std::next(record); later != ticks_.end(); ++later) {
        if (const auto found = later->second.find(name); found != later->second.end()) {
            const auto span = static_cast<double>(later->first - record->first);
            const auto fraction =
                static_cast<float>(std::clamp((view.view - static_cast<double>(record->first)) / span, 0.0, 1.0));
            body.translation = body.translation + ((found->second.translation - body.translation) * fraction);
            body.rotation = slerp_rotation(body.rotation, found->second.rotation, fraction);
            break;
        }
        if (!is_held(later->first, name)) {
            break;
        }
    }
    return body;
}

bool PoseHistory::is_at(std::string_view name, double view) const {
    const auto at = clamp_view(view);
    return at.has_value() && pose_at(name, *at).has_value();
}

PastBodies PoseHistory::at(double view) const {
    PastBodies bodies;
    const auto at = clamp_view(view);
    if (!at.has_value()) {
        return bodies;
    }
    const auto add = [&](const std::string& name) {
        if (auto body = pose_at(name, *at)) {
            bodies.emplace(name, *body);
        }
    };
    for (const auto& [name, body] : ticks_.at(at->before)) {
        add(name);
    }
    if (const auto held = held_.find(at->before); held != held_.end()) {
        std::ranges::for_each(held->second, add);
    }
    return bodies;
}

std::vector<std::pair<std::string, PastBody>> PoseHistory::near(
    double view, const std::function<bool(Vec3, float)>& may_reach) const {
    std::vector<std::pair<std::string, PastBody>> found;
    const auto at = clamp_view(view);
    if (!at.has_value()) {
        return found;
    }
    // The longest an entity's ordinary steps after `before` can carry it from its pose at the view to its anchor.
    float travel = 0.0F;
    for (auto step = steps_.upper_bound(at->before); step != steps_.end(); ++step) {
        travel += step->second;
    }
    for (const auto& [name, anchor] : anchors_) {
        const bool jumped = anchor.jumped_at.has_value() && *anchor.jumped_at > at->before;
        const float grow = anchor.reach + travel;
        const float farthest = coresdk_math::max_of(coresdk_math::abs_of(anchor.translation.x),
                                                    coresdk_math::max_of(coresdk_math::abs_of(anchor.translation.y),
                                                                         coresdk_math::abs_of(anchor.translation.z)));
        const float reach = grow + near_reach_slack + (near_reach_relative_slack * (farthest + grow));
        const bool unbounded = !retreat::engine_physics::is_finite(anchor.translation) || !std::isfinite(reach);
        if (!jumped && !unbounded && !may_reach(anchor.translation, reach)) {
            continue;
        }
        if (auto body = pose_at(name, *at)) {
            found.emplace_back(name, *body);
        }
    }
    return found;
}

}  // namespace retreat::engine_physics_app
