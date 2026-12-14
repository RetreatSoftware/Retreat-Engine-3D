#include <cmath>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"
#include "retreat_engine_visuals/visuals.hpp"

namespace retreat::engine_visuals {

using coresdk_math::Quat;
using coresdk_math::Vec3;
using engine_api::Transform;
using engine_api::VisualMotion;

Transform motion_applied(const VisualMotion& motion, const Transform& base, double seconds) {
    constexpr double full = 2.0 * std::numbers::pi;
    double angle = std::fmod(static_cast<double>(motion.turn) * seconds, full);
    angle = angle < 0.0 ? angle + full : angle;
    float lift = 0.0F;
    if (motion.bob_seconds > 0.0F) {
        const double cycles = seconds / static_cast<double>(motion.bob_seconds);
        const double phase = cycles - std::floor(cycles);
        lift = motion.bob_height * static_cast<float>(std::sin(full * phase));  // drawing only: libm is fine
    }
    const Quat turn = coresdk_math::quat_from_axis_angle({0.0F, 1.0F, 0.0F}, static_cast<float>(angle));
    return {.translation = coresdk_math::rotate(turn, base.translation) + Vec3{0.0F, lift, 0.0F},
            .rotation = turn * base.rotation,
            .scale = base.scale};
}

namespace {

void add_visual_system(engine_api::App& app, const char* id, engine_api::SystemFn run, const char* after) {
    std::vector<std::string> order;
    if (after != nullptr) {
        order.emplace_back(after);
    }
    app.add_system(engine_api::Schedule::Update,
                   engine_api::system_desc(id, run, std::move(order), {}, {std::string(visuals_set)}));
}

void install_once(engine_api::App& app, bool draws) {
    register_visual_commands(app);
    register_effects(app);
    if (!draws) {
        return;
    }
    app.declare_set(engine_api::Schedule::Update, engine_api::set_desc(std::string(visuals_set)));
    add_visual_system(app, "visuals.shapes", &apply_shape_visuals, nullptr);
    add_visual_system(app, "visuals.motion", &apply_visual_motion, "visuals.shapes");
    add_visual_system(app, "visuals.colors", &apply_entity_colors, "visuals.motion");
    add_visual_system(app, "visuals.glows", &apply_material_glows, "visuals.colors");
    add_visual_system(app, "visuals.flashes", &apply_hit_flashes, "visuals.glows");
}

}  // namespace

void install_visuals(engine_api::App& app, bool draws) {
    app.install("engine.visuals", &install_once, draws);
}

}  // namespace retreat::engine_visuals
