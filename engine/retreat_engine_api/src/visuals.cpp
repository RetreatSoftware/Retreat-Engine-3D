#include "retreat_engine_api/visuals.hpp"

#include <cmath>

#include "retreat_engine_api/float_text.hpp"
#include "retreat_engine_api/net_view.hpp"
#include "retreat_engine_api/visual_effects.hpp"

namespace retreat::engine_api {

namespace {

bool is_size(float value) {
    return std::isfinite(value) && value >= 0.0F;
}

bool is_unit(float value) {
    return value >= 0.0F && value <= 1.0F;
}

}  // namespace

std::expected<void, std::string> CrystalVisual::validate() const {
    if (is_size(size.x) && is_size(size.y) && is_size(size.z) && is_size(glow)) {
        return {};
    }
    return std::unexpected("a crystal needs a width, height and depth of 0 or more and a glow of 0 or more, got size " +
                           float_text(size.x) + " x " + float_text(size.y) + " x " + float_text(size.z) + ", glow " +
                           float_text(glow));
}

std::expected<void, std::string> DiscVisual::validate() const {
    const bool sizes_ok = std::isfinite(radius) && radius > 0.0F && is_size(inner_radius) && inner_radius < radius;
    if (sizes_ok && is_unit(opacity)) {
        return {};
    }
    return std::unexpected(
        "a disc needs a radius above 0, an inner radius from 0 up to below it and an opacity from 0 to 1, got radius " +
        float_text(radius) + ", inner radius " + float_text(inner_radius) + ", opacity " + float_text(opacity));
}

std::expected<void, std::string> GroundRectVisual::validate() const {
    const bool sizes_ok = std::isfinite(size.x) && std::isfinite(size.y) && size.x > 0.0F && size.y > 0.0F;
    if (sizes_ok && is_unit(opacity)) {
        return {};
    }
    return std::unexpected("a ground rectangle needs a width and a length above 0 and an opacity from 0 to 1, got " +
                           float_text(size.x) + " x " + float_text(size.y) + ", opacity " + float_text(opacity));
}

std::expected<void, std::string> VisualMotion::validate() const {
    if (std::isfinite(turn) && std::isfinite(bob_height) && is_size(bob_seconds)) {
        return {};
    }
    return std::unexpected("visual motion needs finite numbers and bob seconds of 0 or more, got turn " +
                           float_text(turn) + ", bob height " + float_text(bob_height) + ", bob seconds " +
                           float_text(bob_seconds));
}

std::optional<HitFlashPhase> hit_flash_phase(float seconds) {
    if (seconds < hit_flash_red_seconds) {
        return HitFlashPhase::Red;
    }
    if (seconds < hit_flash_red_seconds + hit_flash_white_seconds) {
        return HitFlashPhase::White;
    }
    return std::nullopt;
}

std::optional<float> MaterialGlow::factor_of(std::string_view material) const {
    for (const MaterialGlowFactor& entry : factors) {
        if (entry.material == material) {
            return entry.factor;
        }
    }
    return std::nullopt;
}

void add_visual_effect_contract(App& app) {
    World& world = app.world();
    world.init_resource<VisualEffects>();
    world.init_resource<NetViewTick>();
    world.init_resource<NetSimulatedTick>();
}

}  // namespace retreat::engine_api
