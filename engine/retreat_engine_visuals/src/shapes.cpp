// The shape visuals: each kind keeps one child per owner, built from shared unit meshes scaled to the size.
#include "retreat_engine_assets/shapes.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "internal.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_assets/assets.hpp"
#include "retreat_engine_gpu/image.hpp"
#include "retreat_engine_visuals/visuals.hpp"

namespace retreat::engine_visuals {

using coresdk_math::Vec3;
using engine_api::Entity;
using engine_api::Transform;
using engine_api::World;
using engine_assets::MaterialAsset;
using engine_assets::MeshAsset;
using engine_assets::MeshRenderer;

namespace {

/// A resource: the unit meshes every visual of a kind shares.
struct UnitMeshes {
    std::shared_ptr<const MeshAsset> sphere;
    std::shared_ptr<const MeshAsset> box;
    std::shared_ptr<const MeshAsset> crystal;
    std::shared_ptr<const MeshAsset> disc;
    std::shared_ptr<const MeshAsset> square;
};

/// What one visual looks like now; a changed part rebuilds only what it affects.
struct Look {
    Transform base{};
    std::array<float, 3> color{};
    float glow = 0.0F;
    float opacity = 1.0F;
    /// Flat: unlit, blended, both sides, no shadow (disc, ground rect).
    bool flat = false;
    /// A ring's radii; 0 0 for every other shape.
    float ring_outer = 0.0F;
    float ring_inner = 0.0F;
};

/// On the owner: the child built for one kind of visual.
template <class V>
struct Built {
    Entity child{};
    Look look{};
};

std::array<float, 3> rgb(Vec3 color) {
    return {color.x, color.y, color.z};
}

Look shape_look(Vec3 size, Vec3 color, float glow) {
    const Vec3 scale = coresdk_math::max_of(size, {});
    return {.base = {.scale = scale}, .color = rgb(color), .glow = glow};
}

std::optional<Look> look_of(const engine_api::SphereVisual& v) {
    return shape_look({v.radius, v.radius, v.radius}, v.color, v.glow);
}
std::optional<Look> look_of(const engine_api::BoxVisual& v) {
    return shape_look(v.size, v.color, v.glow);
}
std::optional<Look> look_of(const engine_api::CrystalVisual& v) {
    return shape_look(v.size, v.color, v.glow);
}
std::optional<Look> look_of(const engine_api::DiscVisual& v) {
    if (!v.validate()) {
        return std::nullopt;
    }
    const bool ring = v.inner_radius > 0.0F;
    const float scale = ring ? 1.0F : v.radius;
    return Look{.base = {.scale = {scale, 1.0F, scale}},
                .color = rgb(v.color),
                .opacity = v.opacity,
                .flat = true,
                .ring_outer = ring ? v.radius : 0.0F,
                .ring_inner = v.inner_radius};
}
std::optional<Look> look_of(const engine_api::GroundRectVisual& v) {
    if (!v.validate()) {
        return std::nullopt;
    }
    return Look{
        .base = {.scale = {v.size.x, 1.0F, v.size.y}}, .color = rgb(v.color), .opacity = v.opacity, .flat = true};
}

std::shared_ptr<const MeshAsset> mesh_for(const engine_api::SphereVisual& /*kind*/, const UnitMeshes& units,
                                          const Look& /*look*/) {
    return units.sphere;
}
std::shared_ptr<const MeshAsset> mesh_for(const engine_api::BoxVisual& /*kind*/, const UnitMeshes& units,
                                          const Look& /*look*/) {
    return units.box;
}
std::shared_ptr<const MeshAsset> mesh_for(const engine_api::CrystalVisual& /*kind*/, const UnitMeshes& units,
                                          const Look& /*look*/) {
    return units.crystal;
}
std::shared_ptr<const MeshAsset> mesh_for(const engine_api::DiscVisual& /*kind*/, const UnitMeshes& units,
                                          const Look& look) {
    return look.ring_outer > 0.0F ? engine_assets::disc_mesh(look.ring_outer, look.ring_inner) : units.disc;
}
std::shared_ptr<const MeshAsset> mesh_for(const engine_api::GroundRectVisual& /*kind*/, const UnitMeshes& units,
                                          const Look& /*look*/) {
    return units.square;
}

std::shared_ptr<const MaterialAsset> material_for(const Look& look) {
    auto material = std::make_shared<MaterialAsset>();
    material->base_color = {engine_gpu::srgb_to_linear(look.color[0]), engine_gpu::srgb_to_linear(look.color[1]),
                            engine_gpu::srgb_to_linear(look.color[2]), look.opacity};
    material->metallic = 0.0F;
    material->roughness = 0.5F;
    if (look.flat) {
        material->alpha_mode = engine_assets::AlphaMode::Blend;
        material->unlit = true;
        material->double_sided = true;
    } else {
        for (std::size_t i = 0; i < 3; ++i) {
            material->emissive[i] = material->base_color[i] * look.glow;
        }
    }
    return material;
}

/// Something that shines, and a flat warning, casts no shadow.
bool casts_shadow(const Look& look) {
    return !look.flat && !(look.glow > 0.0F);
}

template <class V>
void apply_kind(World& world, const char* suffix) {
    // Visuals taken off their owner take their child with them.
    for (const Entity owner : world.holders_of<Built<V>>()) {
        if (!world.has<V>(owner)) {
            world.despawn(world.get<Built<V>>(owner).child);
            world.remove<Built<V>>(owner);
        }
    }
    const auto& units = world.resource<const UnitMeshes>();
    for (const Entity owner : world.holders_of<V>()) {
        const V visual = world.get<V>(owner);
        const std::optional<Look> look = look_of(visual);
        if (!look) {
            continue;
        }
        auto* built = world.try_get<Built<V>>(owner);
        if (built != nullptr && !world.is_alive(built->child)) {
            world.remove<Built<V>>(owner);
            built = nullptr;
        }
        if (built == nullptr) {
            if (!world.has<Transform>(owner)) {
                world.add<Transform>(owner);
            }
            const Entity child = world.spawn();
            if (const auto name = world.name_of(owner)) {
                // A child's name starts with its owner's, so it is never empty.
                if (!world.set_name(child, std::string(*name) + suffix)) {
                    world.clear_name(child);
                }
            }
            world.add<Transform>(child, look->base);
            world.add<VisualBase>(child, VisualBase{.transform = look->base});
            world.add<MeshRenderer>(child, MeshRenderer{.mesh = mesh_for(visual, units, *look),
                                                        .material = material_for(*look),
                                                        .casts_shadow = casts_shadow(*look)});
            world.set_parent(child, owner);
            world.add<Built<V>>(owner, Built<V>{.child = child, .look = *look});
            continue;
        }
        const Look& old = built->look;
        const bool recolored = old.color != look->color || old.glow != look->glow || old.opacity != look->opacity;
        const bool reshaped = old.ring_outer != look->ring_outer || old.ring_inner != look->ring_inner;
        auto& renderer = world.get<MeshRenderer>(built->child);
        if (recolored) {
            renderer.material = material_for(*look);
            renderer.casts_shadow = casts_shadow(*look);
        }
        if (reshaped) {
            renderer.mesh = mesh_for(visual, units, *look);
        }
        world.get<VisualBase>(built->child).transform = look->base;
        built->look = *look;
    }
}

}  // namespace

void apply_shape_visuals(World& world) {
    if (!world.has_resource<UnitMeshes>()) {
        world.insert_resource(UnitMeshes{.sphere = engine_assets::sphere_mesh(1.0F),
                                         .box = engine_assets::cube_mesh(1.0F),
                                         .crystal = engine_assets::crystal_mesh(),
                                         .disc = engine_assets::disc_mesh(1.0F),
                                         .square = engine_assets::plane_mesh(1.0F)});
    }
    apply_kind<engine_api::SphereVisual>(world, "/sphere");
    apply_kind<engine_api::BoxVisual>(world, "/box");
    apply_kind<engine_api::CrystalVisual>(world, "/crystal");
    apply_kind<engine_api::DiscVisual>(world, "/disc");
    apply_kind<engine_api::GroundRectVisual>(world, "/rect");
}

void apply_visual_motion(World& world) {
    // As animation poses: the fixed clock, plus the part of a tick drawn (zero under scripts).
    const auto& time = world.resource<const engine_api::FixedTime>();
    const auto seconds = static_cast<double>(time.elapsed_ns() + time.overstep_ns()) * 1e-9;
    for (const Entity child : world.holders_of<VisualBase>()) {
        const Transform base = world.get<const VisualBase>(child).transform;
        const auto* motion = world.try_get<const engine_api::VisualMotion>(world.parent_of(child));
        world.add<Transform>(child, motion != nullptr ? motion_applied(*motion, base, seconds) : base);
    }
}

}  // namespace retreat::engine_visuals
