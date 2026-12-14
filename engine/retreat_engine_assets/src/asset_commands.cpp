#include "retreat_engine_assets/asset_commands.hpp"

#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/float_text.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/art_zones.hpp"
#include "retreat_engine_assets/hot_reload.hpp"
#include "retreat_engine_assets/prefab.hpp"
#include "retreat_engine_assets/shader_materials.hpp"
#include "retreat_engine_core/asset_paths.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_gpu/image.hpp"

namespace retreat::engine_assets {

using engine_api::CommandArgs;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::Entity;
using engine_api::Transform;
using engine_api::World;
using engine_core::PendingCommandWork;

namespace {

constexpr std::array<std::string_view, 2> model_extensions{"glb", "gltf"};
constexpr std::array<std::string_view, 1> texture_extensions{"png"};

/// On a model's root while its file loads. The ticket dies with the component, so however the load ends (the model
/// arrives, the entity is despawned, the marker is removed) the wait is given back exactly once.
struct LoadingModel {
    std::shared_ptr<bool> ticket{};
};

struct PendingModel {
    std::weak_ptr<bool> ticket{};
    Entity entity{};
    std::string name{};
    std::shared_ptr<ModelSlot> slot{};
    std::string written_path{};
    std::uint64_t epoch = 0;
};

struct PendingTexture {
    std::shared_ptr<TextureAsset> texture{};
    std::string written_path{};
    std::uint64_t epoch = 0;
};

struct PendingReload {
    std::shared_ptr<TextureAsset> texture{};
    /// The texture's version when the wait began.
    std::uint32_t version = 0;
    std::uint64_t epoch = 0;
};

/// A resource.
struct PendingAssets {
    std::vector<PendingModel> models{};
    std::vector<PendingTexture> textures{};
    std::vector<PendingReload> reloads{};
};

CommandResult model_spawn_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto path = args.parse<std::string>(1, "path");
    if (!path) {
        return std::unexpected(path.error());
    }
    const auto x = args.parse<float>(2, "x");
    const auto y = args.parse<float>(3, "y");
    const auto z = args.parse<float>(4, "z");
    const auto scale = args.parse<float>(5, "scale");
    for (const auto* value : {&x, &y, &z, &scale}) {
        if (!*value) {
            return std::unexpected(value->error());
        }
    }
    if (!(std::isfinite(*scale) && *scale > 0.0F)) {
        return std::unexpected(args.failure("scale must be a positive number, got " + engine_api::float_text(*scale)));
    }
    if (const auto free = engine_api::ensure_name_is_free_for_command(world, args, *name); !free) {
        return std::unexpected(free.error());
    }
    const auto spawned =
        spawn_model(world, *name, *path, Transform{.translation = {*x, *y, *z}, .scale = {*scale, *scale, *scale}});
    if (!spawned) {
        return std::unexpected(args.failure(spawned.error()));
    }
    return CommandOutcome::proceed();
}

/// The named entity and every descendant that draws a mesh, parent first.
std::expected<std::vector<Entity>, engine_api::CommandError> material_targets(World& world, const CommandArgs& args,
                                                                              const std::string& name) {
    const auto root = engine_api::find_unique_entity_by_name(world, args, name);
    if (!root) {
        return std::unexpected(root.error());
    }
    std::vector<Entity> targets;
    std::vector<Entity> to_visit{*root};
    while (!to_visit.empty()) {
        const Entity entity = to_visit.back();
        to_visit.pop_back();
        const auto* renderer = world.try_get<const MeshRenderer>(entity);
        if (renderer != nullptr && renderer->shader.empty()) {
            targets.push_back(entity);
        }
        const std::vector<Entity> children = world.children_of(entity);
        to_visit.insert(to_visit.end(), children.rbegin(), children.rend());
    }
    if (targets.empty()) {
        return std::unexpected(
            args.failure("entity `" + name + "` and its children have no StandardMaterial to change"));
    }
    return targets;
}

/// Gives every target its own edited copy of its material: the shared one is never changed.
template <class Edit>
void edit_copies(World& world, const std::vector<Entity>& targets, const Edit& edit) {
    for (const Entity target : targets) {
        auto& renderer = world.get<MeshRenderer>(target);
        auto copy = renderer.material != nullptr ? std::make_shared<MaterialAsset>(*renderer.material)
                                                 : std::make_shared<MaterialAsset>();
        copy->id = next_asset_id();
        edit(*copy);
        renderer.material = std::move(copy);
    }
}

CommandResult set_color_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    constexpr std::array<std::string_view, 3> channels{"red", "green", "blue"};
    std::array<float, 3> color{};
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto value = args.parse<float>(i + 1, channels[i]);
        if (!value) {
            return std::unexpected(value.error());
        }
        if (!(*value >= 0.0F && *value <= 1.0F)) {
            return std::unexpected(args.failure("<" + std::string(channels[i]) +
                                                "> must be between 0 and 1 (sRGB), got " +
                                                engine_api::float_text(*value)));
        }
        color[i] = *value;
    }
    const auto targets = material_targets(world, args, *name);
    if (!targets) {
        return std::unexpected(targets.error());
    }
    edit_copies(world, *targets, [&color](MaterialAsset& material) {
        material.base_color = {engine_gpu::srgb_to_linear(color[0]), engine_gpu::srgb_to_linear(color[1]),
                               engine_gpu::srgb_to_linear(color[2]), 1.0F};
    });
    return CommandOutcome::proceed();
}

CommandResult set_texture_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto path = args.parse<std::string>(1, "path");
    if (!path) {
        return std::unexpected(path.error());
    }
    auto& server = world.resource<AssetServer>();
    const auto location =
        engine_core::resolve_asset_location(*path, "PNG texture", texture_extensions, server.has_file_system());
    if (!location) {
        return std::unexpected(args.failure(location.error().message));
    }
    const auto targets = material_targets(world, args, *name);
    if (!targets) {
        return std::unexpected(targets.error());
    }
    const std::shared_ptr<TextureAsset> texture = server.request_texture(location->path);
    edit_copies(world, *targets, [&texture](MaterialAsset& material) {
        material.base_texture = {.texture = texture, .sampler = {}};
        material.base_color = {1.0F, 1.0F, 1.0F, 1.0F};
    });
    auto& pending = world.resource<PendingCommandWork>();
    pending.start();
    world.resource<PendingAssets>().textures.push_back(
        {.texture = texture, .written_path = *path, .epoch = pending.epoch()});
    return CommandOutcome::proceed();
}

/// Every mesh entity at or below `name`, shader materials included.
std::expected<std::vector<Entity>, engine_api::CommandError> shader_targets(World& world, const CommandArgs& args,
                                                                            const std::string& name) {
    const auto root = engine_api::find_unique_entity_by_name(world, args, name);
    if (!root) {
        return std::unexpected(root.error());
    }
    std::vector<Entity> targets;
    std::vector<Entity> to_visit{*root};
    while (!to_visit.empty()) {
        const Entity entity = to_visit.back();
        to_visit.pop_back();
        if (world.has<MeshRenderer>(entity)) {
            targets.push_back(entity);
        }
        const std::vector<Entity> children = world.children_of(entity);
        to_visit.insert(to_visit.end(), children.rbegin(), children.rend());
    }
    if (targets.empty()) {
        return std::unexpected(args.failure("entity `" + name + "` and its children have no mesh to put a shader on"));
    }
    return targets;
}

CommandResult shader_apply_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto material = args.parse<std::string>(1, "material");
    if (!material) {
        return std::unexpected(material.error());
    }
    auto& registry = world.resource<ShaderMaterialRegistry>();
    if (!registry.materials.contains(*material)) {
        std::string known;
        for (const auto& [registered, desc] : registry.materials) {
            known += (known.empty() ? "" : ", ") + registered;
        }
        return std::unexpected(args.failure("unknown shader material `" + *material + "`; registered: " + known));
    }
    const auto targets = shader_targets(world, args, *name);
    if (!targets) {
        return std::unexpected(targets.error());
    }
    for (const Entity target : *targets) {
        world.get<MeshRenderer>(target).shader = *material;
    }
    if (registry.draws) {
        auto& pending = world.resource<PendingCommandWork>();
        pending.start();
        registry.awaiting.push_back({.material = *material, .epoch = pending.epoch()});
    }
    return CommandOutcome::proceed();
}

CommandResult wait_for_reload_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto path = args.parse<std::string>(0, "path");
    if (!path) {
        return std::unexpected(path.error());
    }
    const auto& server = world.resource<AssetServer>();
    const auto location =
        engine_core::resolve_asset_location(*path, "PNG texture", texture_extensions, server.has_file_system());
    if (!location) {
        return std::unexpected(args.failure(location.error().message));
    }
    const std::shared_ptr<TextureAsset> texture = server.held_texture(location->path);
    if (texture == nullptr) {
        return std::unexpected(args.failure("texture `" + *path +
                                            "` is not loaded, so it cannot be reloaded; use it first (e.g. "
                                            "material.set_texture)"));
    }
    auto& pending = world.resource<PendingCommandWork>();
    pending.start();
    world.resource<PendingAssets>().reloads.push_back(
        {.texture = texture, .version = texture->version, .epoch = pending.epoch()});
    return CommandOutcome::proceed();
}

/// Frames between two looks at the watched files.
constexpr std::uint32_t watch_interval = 15;

struct TextureWatch {  // NOLINT(bugprone-exception-escape): MSVC's std::map and std::set allocate when moved
    FileStamps stamps;
    std::uint32_t frame = 0;
};

void watch_textures(World& world) {
    const auto* folder = world.try_resource<const AssetFolder>();
    if (folder == nullptr) {
        return;
    }
    auto& watch = world.resource<TextureWatch>();
    if (++watch.frame < watch_interval) {
        return;
    }
    watch.frame = 0;
    auto& server = world.resource<AssetServer>();
    for (const std::string& path : server.texture_paths()) {
        if (watch.stamps.changed(asset_file(*folder, path))) {
            server.reload_texture(path);
        }
    }
}

std::string load_failure(const std::string& subject, std::string_view error) {
    return subject + " (relative paths start in the app's assets folder): " + std::string(error);
}

void apply_loads(World& world) {
    auto& pending = world.resource<PendingCommandWork>();
    for (const std::string& warning : world.resource<AssetServer>().update()) {
        engine_core::log_info(world, "warning: " + warning);
    }
    auto& waiting = world.resource<PendingAssets>();
    // A wait that was abandoned (timed out) is nobody's to give back.
    const auto current = [&pending](std::uint64_t epoch) { return epoch == pending.epoch(); };
    std::erase_if(waiting.models, [&](const PendingModel& model) {
        if (model.ticket.expired()) {
            if (current(model.epoch)) {
                pending.finish();
            }
            return true;
        }
        std::string error;
        const AssetState state = loaded_state(*model.slot, error);
        if (state == AssetState::Loading) {
            return false;
        }
        if (state == AssetState::Failed) {
            if (current(model.epoch)) {
                pending.fail(
                    load_failure("model `" + model.name + "` could not load `" + model.written_path + "`", error));
            }
            world.despawn(model.entity);
            return true;
        }
        instantiate_model(world, model.entity, model.name, model.slot->data);
        world.remove<LoadingModel>(model.entity);
        if (current(model.epoch)) {
            pending.finish();
        }
        return true;
    });
    std::erase_if(waiting.textures, [&](const PendingTexture& load) {
        if (load.texture->state == AssetState::Loading) {
            return false;
        }
        if (current(load.epoch)) {
            if (load.texture->state == AssetState::Failed) {
                pending.fail(load_failure("texture `" + load.written_path + "` could not load", load.texture->error));
            } else {
                pending.finish();
            }
        }
        return true;
    });
    std::erase_if(waiting.reloads, [&](const PendingReload& reload) {
        if (reload.texture->version == reload.version) {
            return false;
        }
        if (current(reload.epoch)) {
            pending.finish();
        }
        return true;
    });
}

// Only an empty name is refused, and these all start with the model's.
void name_entity(World& world, Entity entity, const std::string& name) {
    if (name.empty()) {
        return;
    }
    if (!world.set_name(entity, name)) {
        world.clear_name(entity);
    }
}

void spawn_node(World& world, const ModelData& model, std::uint32_t index, Entity parent, Entity root,
                const std::string& prefix, std::vector<Entity>& nodes,
                std::vector<std::pair<Entity, std::size_t>>& skinned) {
    const ModelNode& node = model.nodes[index];
    const Entity entity = world.spawn();
    nodes[index] = entity;
    name_entity(world, entity, prefix.empty() ? prefix : prefix + node.name);
    world.add<Transform>(entity, node.local);
    world.add<GltfNode>(entity, GltfNode{.model = root, .index = index, .original_name = node.name});
    world.set_parent(entity, parent);
    for (const ModelPrimitive& primitive : node.primitives) {
        const Entity mesh = world.spawn();
        name_entity(world, mesh, prefix.empty() ? prefix : prefix + primitive.name);
        world.add<Transform>(mesh);
        world.add<MeshRenderer>(mesh, MeshRenderer{.mesh = primitive.mesh,
                                                   .material = primitive.material,
                                                   .placed_by = primitive.skin >= 0 ? root : Entity{}});
        world.set_parent(mesh, entity);
        if (primitive.skin >= 0) {
            skinned.emplace_back(mesh, static_cast<std::size_t>(primitive.skin));
        }
    }
    for (const std::uint32_t child : node.children) {
        spawn_node(world, model, child, entity, root, prefix, nodes, skinned);
    }
}

void install_once(engine_api::App& app, std::unique_ptr<AssetBackend> backend, bool has_file_system) {
    World& world = app.world();
    world.insert_resource(AssetServer(std::move(backend), has_file_system));
    world.init_resource<PendingAssets>();
    world.init_resource<ShaderMaterialRegistry>();
    world.init_resource<TextureWatch>();
    engine_api::register_command(app, "shader.apply", "shader.apply <name> <material>", &shader_apply_command);
    engine_api::register_command(app, "texture.wait_for_reload", "texture.wait_for_reload <path>",
                                 &wait_for_reload_command);
    app.add_system(engine_api::Schedule::PreUpdate, engine_api::system_desc("assets.watch_textures", &watch_textures));
    engine_api::register_command(app, "model.spawn", "model.spawn <name> <path> <x> <y> <z> <scale>",
                                 &model_spawn_command);
    engine_api::register_command(app, "material.set_color", "material.set_color <name> <red> <green> <blue>",
                                 &set_color_command);
    engine_api::register_command(app, "material.set_texture", "material.set_texture <name> <path>",
                                 &set_texture_command);
    app.add_system(engine_api::Schedule::PreUpdate,
                   engine_api::system_desc(std::string(apply_loads_system), &apply_loads));
    install_prefabs(app);
    install_art_zones(app);
}

}  // namespace

std::expected<Entity, std::string> spawn_model(World& world, std::string_view name, const std::string& path,
                                               const Transform& transform) {
    auto& server = world.resource<AssetServer>();
    const auto location =
        engine_core::resolve_asset_location(path, "glTF model", model_extensions, server.has_file_system());
    if (!location) {
        return std::unexpected(location.error().message);
    }
    const auto entity = world.spawn_named(name);
    if (!entity) {
        return std::unexpected(entity.error().message);
    }
    world.add<Transform>(*entity, transform);
    auto ticket = std::make_shared<bool>(true);
    world.add<LoadingModel>(*entity, LoadingModel{.ticket = ticket});
    auto& pending = world.resource<PendingCommandWork>();
    pending.start();
    world.resource<PendingAssets>().models.push_back({.ticket = ticket,
                                                      .entity = *entity,
                                                      .name = std::string(name),
                                                      .slot = server.request_model(location->path),
                                                      .written_path = path,
                                                      .epoch = pending.epoch()});
    return *entity;
}

bool is_model_loading(World& world, Entity entity) {
    return world.has<LoadingModel>(entity);
}

void register_shader_material(engine_api::App& app, const std::string& name, ShaderMaterialDesc desc) {
    World& world = app.world();
    world.init_resource<ShaderMaterialRegistry>();
    if (!world.resource<ShaderMaterialRegistry>().materials.emplace(name, std::move(desc)).second) {
        throw engine_api::FatalError("shader material `" + name + "` is registered twice; give each its own name");
    }
}

void instantiate_model(World& world, Entity root, std::string_view name,
                       const std::shared_ptr<const ModelData>& model) {
    const std::string prefix = name.empty() ? std::string() : std::string(name) + "/";
    const Entity scene = world.spawn();
    name_entity(world, scene, prefix.empty() ? prefix : prefix + model->scene_name);
    world.add<Transform>(scene);
    world.set_parent(scene, root);
    std::vector<Entity> nodes(model->nodes.size());
    std::vector<std::pair<Entity, std::size_t>> skinned;  // mesh entity, skin
    for (const std::uint32_t node : model->roots) {
        spawn_node(world, *model, node, scene, root, prefix, nodes, skinned);
    }
    // Once every node has its entity: a skin's joints may be anywhere in the tree.
    for (const auto& [mesh, index] : skinned) {
        const std::shared_ptr<const ModelSkin> skin(model, &model->skins[index]);
        SkinnedMesh component{.skin = skin};
        for (const std::uint32_t joint : skin->joints) {
            component.joints.push_back(nodes[joint]);
        }
        world.add<SkinnedMesh>(mesh, std::move(component));
    }
    world.add<ModelInstance>(root, ModelInstance{.data = model});
}

void install_asset_commands(engine_api::App& app, std::unique_ptr<AssetBackend> backend, bool has_file_system) {
    app.install("engine.assets", &install_once, std::move(backend), has_file_system);
}

}  // namespace retreat::engine_assets
