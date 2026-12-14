// EntityColor, MaterialGlow and HitFlash. Each gives a part its own material and remembers what it had; a part drawn
// with a shader material is left alone.
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_assets/assets.hpp"
#include "retreat_engine_gpu/image.hpp"
#include "retreat_engine_visuals/visuals.hpp"

namespace retreat::engine_visuals {

using engine_api::Entity;
using engine_api::World;
using engine_assets::MaterialAsset;
using engine_assets::MeshRenderer;
using Material = std::shared_ptr<const MaterialAsset>;

namespace {

struct AppliedColor {
    coresdk_math::Vec3 color{};
    bool flat = false;
    Material material;
};

struct GlowPart {
    Entity owner{};
    std::string material;
    Material original;
    Material own;
    /// The factor `own` shows.
    float factor = 1.0F;
};

struct FlashedPart {
    Entity owner{};
    Material original;
};

/// On a flashing owner: when it was hit.
struct HitFlashClock {
    engine_api::DurationNs since_ns = 0;
};

/// A resource: the two flat materials every flash shares.
struct FlashMaterials {
    Material red;
    Material white;
};

/// `root` and everything below it that draws a mesh with a standard material.
std::vector<Entity> parts_under(World& world, Entity root, bool with_root) {
    std::vector<Entity> parts;
    std::vector<Entity> to_visit = with_root ? std::vector<Entity>{root} : world.children_of(root);
    while (!to_visit.empty()) {
        const Entity entity = to_visit.back();
        to_visit.pop_back();
        const auto* renderer = world.try_get<const MeshRenderer>(entity);
        if (renderer != nullptr && renderer->material != nullptr && renderer->shader.empty()) {
            parts.push_back(entity);
        }
        const std::vector<Entity> children = world.children_of(entity);
        to_visit.insert(to_visit.end(), children.begin(), children.end());
    }
    return parts;
}

std::shared_ptr<MaterialAsset> copy_of(const MaterialAsset& material) {
    auto copy = std::make_shared<MaterialAsset>(material);
    copy->id = engine_assets::next_asset_id();
    return copy;
}

Material glowing_copy(const MaterialAsset& original, float factor) {
    auto copy = copy_of(original);
    for (float& channel : copy->emissive) {
        channel *= factor > 0.0F ? factor : 0.0F;
    }
    return copy;
}

/// Brighter than 1 because tonemapping draws 1.0 as light grey.
constexpr float flash_white = 8.0F;

Material flat_material(float red, float green, float blue) {
    auto material = std::make_shared<MaterialAsset>();
    material->base_color = {red, green, blue, 1.0F};
    material->unlit = true;
    return material;
}

/// The part's material outside a hit flash: what the flash gives back while one shows.
Material& own_material(World& world, Entity part) {
    if (auto* flashed = world.try_get<FlashedPart>(part)) {
        return flashed->original;
    }
    return world.get<MeshRenderer>(part).material;
}

}  // namespace

void apply_entity_colors(World& world) {
    for (const Entity owner : world.holders_of<engine_api::EntityColor>()) {
        const coresdk_math::Vec3 color = world.get<const engine_api::EntityColor>(owner).color;
        const bool flat = world.has<engine_api::EntityColorFlat>(owner);
        for (const Entity part : parts_under(world, owner, true)) {
            // A flashing part is colored again once its flash has ended.
            if (world.has<KeepsColor>(part) || world.has<FlashedPart>(part)) {
                continue;
            }
            auto& renderer = world.get<MeshRenderer>(part);
            const auto* applied = world.try_get<const AppliedColor>(part);
            if (applied != nullptr && applied->color == color && applied->flat == flat &&
                applied->material == renderer.material) {
                continue;
            }
            auto copy = copy_of(*renderer.material);
            copy->base_color = {engine_gpu::srgb_to_linear(color.x), engine_gpu::srgb_to_linear(color.y),
                                engine_gpu::srgb_to_linear(color.z), 1.0F};
            if (flat) {
                copy->base_texture = {};
            }
            renderer.material = std::move(copy);
            world.add<AppliedColor>(part, AppliedColor{.color = color, .flat = flat, .material = renderer.material});
        }
    }
}

void apply_material_glows(World& world) {
    for (const Entity owner : world.holders_of<engine_api::MaterialGlow>()) {
        const engine_api::MaterialGlow glow = world.get<const engine_api::MaterialGlow>(owner);
        for (const Entity part : parts_under(world, owner, false)) {
            Material& material = own_material(world, part);
            auto* shown = world.try_get<GlowPart>(part);
            const std::string name = shown != nullptr ? shown->material : material->name;
            const auto factor = glow.factor_of(name);
            if (!factor) {
                continue;
            }
            if (shown == nullptr) {
                const Material own = glowing_copy(*material, *factor);
                world.add<GlowPart>(
                    part,
                    GlowPart{.owner = owner, .material = name, .original = material, .own = own, .factor = *factor});
                material = own;
                continue;
            }
            const Material old = shown->own;
            if (shown->factor != *factor) {
                shown->own = glowing_copy(*shown->original, *factor);
                shown->factor = *factor;
            }
            if (material == shown->original || material == old) {
                material = shown->own;
            }
        }
    }
    // Parts whose owner no longer glows get their own material back.
    for (const Entity part : world.holders_of<GlowPart>()) {
        const auto& glow = world.get<const GlowPart>(part);
        if (world.has<engine_api::MaterialGlow>(glow.owner)) {
            continue;
        }
        if (world.has<MeshRenderer>(part)) {
            if (Material& material = own_material(world, part); material == glow.own) {
                material = glow.original;
            }
        }
        world.remove<GlowPart>(part);
    }
}

void apply_hit_flashes(World& world) {
    const auto& time = world.resource<const engine_api::FixedTime>();
    const engine_api::DurationNs now = time.elapsed_ns() + time.overstep_ns();
    for (const Entity owner : world.holders_of<engine_api::HitFlash>()) {
        auto& hit = world.get<engine_api::HitFlash>(owner);
        if (!hit.started || !world.has<HitFlashClock>(owner)) {
            hit.started = true;
            world.add<HitFlashClock>(owner, HitFlashClock{.since_ns = now});
        }
        const auto seconds =
            static_cast<float>(static_cast<double>(now - world.get<const HitFlashClock>(owner).since_ns) * 1e-9);
        const auto phase = engine_api::hit_flash_phase(seconds);
        if (!phase) {
            world.remove<engine_api::HitFlash>(owner);
            world.remove<HitFlashClock>(owner);
            continue;
        }
        if (!world.has_resource<FlashMaterials>()) {
            world.insert_resource(FlashMaterials{.red = flat_material(1.0F, 0.0F, 0.0F),
                                                 .white = flat_material(flash_white, flash_white, flash_white)});
        }
        const auto& made = world.resource<const FlashMaterials>();
        const Material wanted = *phase == engine_api::HitFlashPhase::Red ? made.red : made.white;
        for (const Entity part : parts_under(world, owner, true)) {
            auto& renderer = world.get<MeshRenderer>(part);
            if (!world.has<FlashedPart>(part)) {
                world.add<FlashedPart>(part, FlashedPart{.owner = owner, .original = renderer.material});
            }
            renderer.material = wanted;
        }
    }
    for (const Entity part : world.holders_of<FlashedPart>()) {
        const auto& flashed = world.get<const FlashedPart>(part);
        if (world.has<engine_api::HitFlash>(flashed.owner)) {
            continue;
        }
        if (auto* renderer = world.try_get<MeshRenderer>(part)) {
            renderer->material = flashed.original;
        }
        world.remove<FlashedPart>(part);
    }
}

const char* flash_shown(World& world, Entity owner) {
    if (!world.has_resource<FlashMaterials>()) {
        return "none";
    }
    const auto& made = world.resource<const FlashMaterials>();
    for (const Entity part : parts_under(world, owner, true)) {
        const Material& drawn = world.get<const MeshRenderer>(part).material;
        if (drawn == made.red) {
            return "red";
        }
        if (drawn == made.white) {
            return "white";
        }
    }
    return "none";
}

std::vector<float> glow_factors(World& world, Entity owner, std::string_view material) {
    std::vector<float> factors;
    for (const Entity part : world.holders_of<GlowPart>()) {
        const auto& glow = world.get<const GlowPart>(part);
        if (glow.owner == owner && glow.material == material) {
            factors.push_back(glow.factor);
        }
    }
    return factors;
}

}  // namespace retreat::engine_visuals
