#include "retreat_engine_animation/character.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "retreat_engine_animation/animation.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/physics_body.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/asset_commands.hpp"
#include "retreat_engine_assets/shapes.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_visuals/visuals.hpp"

namespace retreat::engine_animation {

using engine_api::AnimationPlayback;
using engine_api::AnimationSetup;
using engine_api::AttachmentMount;
using engine_api::CharacterOutfit;
using engine_api::CharacterVisual;
using engine_api::ClipPlayback;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::Entity;
using engine_api::HiddenByOutfit;
using engine_api::Schedule;
using engine_api::Transform;
using engine_api::VisualAttachment;
using engine_api::World;
using engine_assets::GltfNode;
using engine_assets::ModelInstance;
using engine_assets::SkinnedMesh;

std::vector<std::optional<std::size_t>> kept_pieces(const std::vector<VisualAttachment>& old,
                                                    const std::vector<VisualAttachment>& wanted) {
    std::vector<bool> used(old.size(), false);
    std::vector<std::optional<std::size_t>> kept;
    kept.reserve(wanted.size());
    for (const VisualAttachment& one : wanted) {
        std::optional<std::size_t> found;
        for (std::size_t i = 0; i < old.size() && !found; ++i) {
            if (!used[i] && old[i] == one) {
                used[i] = true;
                found = i;
            }
        }
        kept.push_back(found);
    }
    return kept;
}

namespace {

/// On the owner: the visual child and what it was made from.
struct BuiltVisual {
    std::optional<std::string> model{};
    Entity child{};
    std::vector<ClipPlayback> clips{};
};

/// On an attachment's model entity: how it is mounted and whether that is done.
struct OutfitPiece {
    AttachmentMount mount{};
    bool bound = false;
};

/// On the owner: what its outfit was built from and on which visual child.
struct BuiltOutfit {
    Entity visual{};
    std::vector<VisualAttachment> attachments{};
    std::vector<Entity> pieces{};
    /// The hidden-part names applied, and the entities hidden for them.
    std::vector<std::string> hidden_names{};
    std::vector<Entity> hidden{};
    /// A failure was reported for this build (reported once).
    bool failed = false;
    /// The number the next piece's name takes (never reused on one owner).
    std::uint64_t next_number = 0;
};

using NodeMap = std::map<std::string, Entity>;

std::string name_of(World& world, Entity entity) {
    return std::string(world.name_of(entity).value_or(std::string_view()));
}

/// Every named entity with `T`, by name (unnamed ones have nothing to build under).
template <class T>
std::vector<Entity> named_with(World& world) {
    std::vector<std::pair<std::string, Entity>> found;
    for (const Entity entity : world.holders_of<T>()) {
        if (const auto name = world.name_of(entity)) {
            found.emplace_back(std::string(*name), entity);
        }
    }
    std::ranges::sort(found, {}, [](const auto& one) { return one.first; });
    std::vector<Entity> out;
    out.reserve(found.size());
    for (const auto& [name, entity] : found) {
        out.push_back(entity);
    }
    return out;
}

void fail_script(World& world, const std::string& message) {
    engine_core::log_error(world, message);
    engine_core::fail_running_script(world, message);
}

Transform visual_transform(const CharacterVisual& visual) {
    const float half = visual.yaw * 0.5F;
    return {.translation = visual.offset,
            .rotation = {0.0F, std::sin(half), 0.0F, std::cos(half)},
            .scale = {visual.scale, visual.scale, visual.scale}};
}

/// The body's shape (a capsule without a body), with a nose towards -Z.
void build_shape(World& world, Entity owner, Entity child, const std::string& child_name) {
    namespace assets = engine_assets;
    const auto* body = world.try_get<engine_api::PhysicsBody>(owner);
    const engine_api::PhysicsShape shape =
        body != nullptr ? body->shape : engine_api::PhysicsShape::capsule(0.5F, 0.4F);
    std::shared_ptr<const assets::MeshAsset> mesh;
    float front = shape.radius;
    float height = 0.0F;
    switch (shape.type) {
        case engine_api::PhysicsShapeType::Cuboid:
            mesh =
                assets::box_mesh(shape.half_extents.x * 2.0F, shape.half_extents.y * 2.0F, shape.half_extents.z * 2.0F);
            front = shape.half_extents.z;
            height = shape.half_extents.y;
            break;
        case engine_api::PhysicsShapeType::Ball:
            mesh = assets::sphere_mesh(shape.radius);
            break;
        case engine_api::PhysicsShapeType::Capsule:
            mesh = assets::capsule_mesh(shape.half_height, shape.radius);
            height = shape.half_height;
            break;
    }
    world.add<assets::MeshRenderer>(
        child, assets::MeshRenderer{.mesh = std::move(mesh), .material = assets::plain_material(0.75F, 0.75F, 0.78F)});
    const auto nose = world.spawn_named(child_name + "/nose");
    if (!nose) {
        fail_script(world, nose.error().message);
        return;
    }
    world.add<Transform>(*nose, Transform{.translation = {0.0F, height * 0.6F, -front}});
    world.add<assets::MeshRenderer>(
        *nose, assets::MeshRenderer{.mesh = assets::box_mesh(front * 0.8F, front * 0.4F, front * 0.5F),
                                    .material = assets::plain_material(0.15F, 0.15F, 0.18F)});
    world.set_parent(*nose, child);
    world.add<engine_visuals::KeepsColor>(*nose);
}

/// Spawns the visual child; a bad model path is reported and gives an empty child.
Entity build_child(World& world, Entity owner, const std::string& name, const CharacterVisual& visual) {
    const std::string child_name = name + std::string(visual_name_suffix);
    const Transform transform = visual_transform(visual);
    Entity child{};
    if (visual.model) {
        const auto spawned = engine_assets::spawn_model(world, child_name, *visual.model, transform);
        if (spawned) {
            child = *spawned;
        } else {
            fail_script(world, "the visual of `" + name + "`: " + spawned.error());
        }
    }
    if (child.is_null()) {
        const auto made = world.spawn_named(child_name);
        if (!made) {
            fail_script(world, "the visual of `" + name + "`: " + made.error().message);
            return child;
        }
        child = *made;
        world.add<Transform>(child, transform);
        if (!visual.model) {
            build_shape(world, owner, child, child_name);
        }
    }
    world.set_parent(child, owner);
    world.add<engine_visuals::VisualBase>(child, engine_visuals::VisualBase{.transform = transform});
    return child;
}

/// A CharacterVisual taken off its owner takes its visual child with it, so the model's assets can be freed.
void drop_visuals_taken_off(World& world) {
    for (const Entity owner : named_with<BuiltVisual>(world)) {
        if (world.has<CharacterVisual>(owner)) {
            continue;
        }
        const Entity child = world.get<BuiltVisual>(owner).child;
        if (world.is_alive(child)) {
            world.despawn(child);
        }
        world.remove<BuiltVisual>(owner);
    }
}

void build_visuals(World& world) {
    drop_visuals_taken_off(world);
    for (const Entity owner : named_with<CharacterVisual>(world)) {
        const std::string name = name_of(world, owner);
        const CharacterVisual visual = world.get<CharacterVisual>(owner);
        const BuiltVisual* built = world.try_get<BuiltVisual>(owner);
        if (built == nullptr || built->model != visual.model) {
            if (built != nullptr && world.is_alive(built->child)) {
                world.despawn(built->child);
            }
            // The visual replaces whatever the entity drew itself.
            if (world.has<engine_assets::MeshRenderer>(owner)) {
                world.remove<engine_assets::MeshRenderer>(owner);
            }
            const Entity child = build_child(world, owner, name, visual);
            world.add<BuiltVisual>(owner, BuiltVisual{.model = visual.model, .child = child});
        }
        const Entity child = world.get<BuiltVisual>(owner).child;
        // A model that failed to load is gone.
        if (!world.is_alive(child)) {
            continue;
        }
        const Transform placed = visual_transform(visual);
        world.add<Transform>(child, placed);
        world.add<engine_visuals::VisualBase>(child, engine_visuals::VisualBase{.transform = placed});
        if (visual.model) {
            // Where the model's clips come from and its masks (a change rebuilds its rig).
            const AnimationSetup* setup = world.try_get<AnimationSetup>(child);
            if (setup == nullptr || !(*setup == visual.animation)) {
                world.add<AnimationSetup>(child, visual.animation);
            }
        }
        if (world.get<BuiltVisual>(owner).clips != visual.clips) {
            world.add<AnimationPlayback>(child, AnimationPlayback{.clips = visual.clips});
            world.get<BuiltVisual>(owner).clips = visual.clips;
        }
    }
}

// ---- outfits ----

/// The character model's own nodes by name below `<visual>/` (the attachments left out).
NodeMap model_nodes(World& world, Entity visual) {
    const std::string prefix = name_of(world, visual) + "/";
    NodeMap nodes;
    std::vector<Entity> pending = world.children_of(visual);
    while (!pending.empty()) {
        const Entity entity = pending.back();
        pending.pop_back();
        if (world.has<OutfitPiece>(entity)) {
            continue;
        }
        if (const auto name = world.name_of(entity)) {
            nodes.emplace(name->starts_with(prefix) ? name->substr(prefix.size()) : *name, entity);
        }
        const std::vector<Entity> children = world.children_of(entity);
        pending.insert(pending.end(), children.begin(), children.end());
    }
    return nodes;
}

std::string node_list(const NodeMap& nodes) {
    std::string out;
    for (const auto& [name, entity] : nodes) {
        out += (out.empty() ? "" : ", ") + name;
    }
    return out;
}

void despawn_pieces(World& world, const std::vector<Entity>& pieces) {
    for (const Entity piece : pieces) {
        if (world.is_alive(piece)) {
            world.despawn(piece);
        }
    }
}

void show_again(World& world, const std::vector<Entity>& hidden) {
    for (const Entity part : hidden) {
        if (world.is_alive(part) && world.has<HiddenByOutfit>(part)) {
            world.remove<HiddenByOutfit>(part);
        }
    }
}

/// An outfit taken off its owner shows the hidden parts again and drops the pieces.
void drop_outfits_taken_off(World& world) {
    for (const Entity owner : named_with<BuiltOutfit>(world)) {
        if (world.has<CharacterOutfit>(owner)) {
            continue;
        }
        const BuiltOutfit built = world.get<BuiltOutfit>(owner);
        world.remove<BuiltOutfit>(owner);
        despawn_pieces(world, built.pieces);
        show_again(world, built.hidden);
    }
}

/// Spawns the pieces again when the attachment list changed or the model was rebuilt.
void rebuild_pieces_if_changed(World& world, Entity owner, const std::string& name, Entity visual,
                               const CharacterOutfit& outfit) {
    BuiltOutfit old;
    if (const BuiltOutfit* built = world.try_get<BuiltOutfit>(owner)) {
        if (built->visual == visual && built->attachments == outfit.attachments) {
            return;
        }
        old = *built;
    }
    if (old.visual != visual) {
        // A rebuilt model has new parts: no piece and nothing hidden of the old one is kept.
        despawn_pieces(world, old.pieces);
        old = BuiltOutfit{.next_number = old.next_number};
    }
    const auto kept = kept_pieces(old.attachments, outfit.attachments);
    for (std::size_t i = 0; i < old.pieces.size(); ++i) {
        if (std::ranges::find(kept, std::optional<std::size_t>(i)) == kept.end() && world.is_alive(old.pieces[i])) {
            world.despawn(old.pieces[i]);
        }
    }
    BuiltOutfit built{.visual = visual,
                      .attachments = outfit.attachments,
                      .hidden_names = old.hidden_names,
                      .hidden = old.hidden,
                      .next_number = old.next_number};
    for (std::size_t i = 0; i < outfit.attachments.size(); ++i) {
        if (kept[i] && *kept[i] < old.pieces.size()) {
            built.pieces.push_back(old.pieces[*kept[i]]);
            continue;
        }
        const std::string piece_name = std::format("{}/{}/{}", name, outfit_name_part, built.next_number++);
        const auto piece = engine_assets::spawn_model(world, piece_name, outfit.attachments[i].model, Transform{});
        if (!piece) {
            fail_script(world, "the outfit of `" + name + "`: " + piece.error());
            built.pieces.emplace_back();  // pieces stay index for index with the attachments
            continue;
        }
        world.set_parent(*piece, visual);
        world.add<HiddenByOutfit>(*piece);
        world.add<OutfitPiece>(*piece, OutfitPiece{.mount = outfit.attachments[i].mount});
        built.pieces.push_back(*piece);
    }
    world.add<BuiltOutfit>(owner, std::move(built));
}

/// Loaded, and its rig built when its clips come from another file (the rig gives the joints their targets).
bool model_ready(World& world, Entity visual) {
    if (engine_assets::is_model_loading(world, visual)) {
        return false;
    }
    const AnimationSetup* setup = world.try_get<AnimationSetup>(visual);
    return setup == nullptr || !setup->clips_from || world.has<AnimationRig>(visual);
}

std::expected<void, std::string> apply_hidden_parts(World& world, Entity owner, const NodeMap& nodes,
                                                    const std::vector<std::string>& parts) {
    std::vector<Entity> wanted;
    for (const std::string& part : parts) {
        const auto found = nodes.find(part);
        if (found == nodes.end()) {
            return std::unexpected("the model has no part `" + part + "` to hide (its nodes: " + node_list(nodes) +
                                   ")");
        }
        wanted.push_back(found->second);
    }
    std::vector<Entity> shown = world.get<BuiltOutfit>(owner).hidden;
    std::erase_if(shown, [&wanted](Entity entity) { return std::ranges::find(wanted, entity) != wanted.end(); });
    show_again(world, shown);
    for (const Entity entity : wanted) {
        world.add<HiddenByOutfit>(entity);
    }
    auto& built = world.get<BuiltOutfit>(owner);
    built.hidden = std::move(wanted);
    built.hidden_names = parts;
    return {};
}

/// Every skin at or below `piece` gets the model's joints of the same glTF names.
std::expected<void, std::string> rebind_skins(World& world, Entity piece, const std::string& piece_name,
                                              const NodeMap& nodes) {
    std::vector<Entity> skinned;
    std::vector<Entity> pending{piece};
    while (!pending.empty()) {
        const Entity entity = pending.back();
        pending.pop_back();
        if (world.has<SkinnedMesh>(entity)) {
            skinned.push_back(entity);
        }
        const std::vector<Entity> children = world.children_of(entity);
        pending.insert(pending.end(), children.begin(), children.end());
    }
    if (skinned.empty()) {
        return std::unexpected("`" + piece_name + "` is mounted as skinned but has no skinned mesh");
    }
    for (const Entity mesh : skinned) {
        std::vector<Entity> joints;
        for (const Entity own : world.get<SkinnedMesh>(mesh).joints) {
            const GltfNode* node = world.is_alive(own) ? world.try_get<GltfNode>(own) : nullptr;
            const std::string joint = node != nullptr ? node->original_name : std::string();
            const auto found = nodes.find(joint);
            if (found == nodes.end()) {
                return std::unexpected("its skin uses joint `" + joint +
                                       "`, which the character model lacks (made on another skeleton?)");
            }
            joints.push_back(found->second);
        }
        world.get<SkinnedMesh>(mesh).joints = std::move(joints);
    }
    return {};
}

/// Mounts one loaded piece (once).
std::expected<void, std::string> bind_piece(World& world, Entity piece, const NodeMap& nodes) {
    const OutfitPiece* state = world.is_alive(piece) ? world.try_get<OutfitPiece>(piece) : nullptr;
    if (state == nullptr || state->bound || !world.has<ModelInstance>(piece)) {
        return {};
    }
    const AttachmentMount mount = state->mount;
    const std::string name = name_of(world, piece);
    if (mount.kind == AttachmentMount::Kind::Joint) {
        const auto node = nodes.find(mount.joint);
        if (node == nodes.end()) {
            return std::unexpected("`" + name + "` is mounted on joint `" + mount.joint +
                                   "`, which the model lacks (its nodes: " + node_list(nodes) + ")");
        }
        world.set_parent(piece, node->second);
        world.add<Transform>(piece, Transform{});
    } else if (const auto rebound = rebind_skins(world, piece, name, nodes); !rebound) {
        return rebound;
    }
    world.remove<HiddenByOutfit>(piece);
    world.get<OutfitPiece>(piece).bound = true;
    return {};
}

std::expected<void, std::string> bind_and_hide(World& world, Entity owner, Entity visual,
                                               const CharacterOutfit& outfit) {
    if (!model_ready(world, visual)) {
        return {};
    }
    const BuiltOutfit* built = world.try_get<BuiltOutfit>(owner);
    if (built == nullptr || built->failed) {
        return {};
    }
    const std::vector<Entity> pieces = built->pieces;
    const bool parts_changed = built->hidden_names != outfit.hidden_parts;
    const NodeMap nodes = model_nodes(world, visual);
    if (parts_changed) {
        if (const auto hidden = apply_hidden_parts(world, owner, nodes, outfit.hidden_parts); !hidden) {
            return hidden;
        }
    }
    for (const Entity piece : pieces) {
        if (const auto bound = bind_piece(world, piece, nodes); !bound) {
            return bound;
        }
    }
    return {};
}

void build_outfits(World& world) {
    for (const Entity owner : named_with<CharacterOutfit>(world)) {
        const Entity visual = visual_child_of(world, owner);
        if (visual.is_null()) {
            continue;
        }
        const std::string name = name_of(world, owner);
        const CharacterOutfit outfit = world.get<CharacterOutfit>(owner);
        rebuild_pieces_if_changed(world, owner, name, visual, outfit);
        if (const auto bound = bind_and_hide(world, owner, visual, outfit); !bound) {
            if (auto* built = world.try_get<BuiltOutfit>(owner); built != nullptr && !built->failed) {
                built->failed = true;
                fail_script(world, "the outfit of `" + name + "`: " + bound.error());
            }
        }
    }
    drop_outfits_taken_off(world);
}

// ---- commands ----

struct Target {
    std::string name{};
    Entity entity{};
};

/// The entity named by argument 0, after checking the argument count.
std::expected<Target, CommandError> target_of(World& world, const CommandArgs& args, std::size_t count) {
    if (const auto counted = args.expect_count(count); !counted) {
        return std::unexpected(counted.error());
    }
    const auto name = args.parse<std::string>(0, "name");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    return Target{.name = *name, .entity = *entity};
}

std::expected<CharacterVisual*, CommandError> visual_of(World& world, const CommandArgs& args, const Target& target) {
    auto* visual = world.try_get<CharacterVisual>(target.entity);
    if (visual == nullptr) {
        return std::unexpected(
            args.failure("`" + target.name + "` has no character visual; run `visual.set_character` first"));
    }
    return visual;
}

CommandResult set_character_command(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(5); !counted) {
        return std::unexpected(counted.error());
    }
    const auto model = args.parse<std::string>(1, "model");
    if (!model) {
        return std::unexpected(model.error());
    }
    const auto scale = args.parse<float>(2, "scale");
    const auto offset_y = args.parse<float>(3, "offset_y");
    const auto yaw = args.parse<float>(4, "yaw");
    for (const auto* value : {&scale, &offset_y, &yaw}) {
        if (!*value) {
            return std::unexpected(value->error());
        }
    }
    if (!(std::isfinite(*scale) && *scale > 0.0F && std::isfinite(*offset_y) && std::isfinite(*yaw))) {
        return std::unexpected(args.failure("the scale is positive and every number finite"));
    }
    const auto target = target_of(world, args, 5);
    if (!target) {
        return std::unexpected(target.error());
    }
    CharacterVisual visual;
    if (const auto* old = world.try_get<CharacterVisual>(target->entity)) {
        visual = *old;
    }
    visual.model = *model == "shape" ? std::nullopt : std::optional<std::string>(*model);
    visual.scale = *scale;
    visual.offset = {0.0F, *offset_y, 0.0F};
    visual.yaw = *yaw;
    world.add<CharacterVisual>(target->entity, std::move(visual));
    return CommandOutcome::proceed();
}

CommandResult use_clips_command(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(2); !counted) {
        return std::unexpected(counted.error());
    }
    const auto path = args.parse<std::string>(1, "path");
    if (!path) {
        return std::unexpected(path.error());
    }
    const auto target = target_of(world, args, 2);
    if (!target) {
        return std::unexpected(target.error());
    }
    const auto visual = visual_of(world, args, *target);
    if (!visual) {
        return std::unexpected(visual.error());
    }
    (*visual)->animation.clips_from = *path;
    return CommandOutcome::proceed();
}

CommandResult play_command(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(3); !counted) {
        return std::unexpected(counted.error());
    }
    const auto clip = args.parse<std::string>(1, "clip");
    if (!clip) {
        return std::unexpected(clip.error());
    }
    const auto speed = args.parse<float>(2, "speed");
    if (!speed) {
        return std::unexpected(speed.error());
    }
    const auto target = target_of(world, args, 3);
    if (!target) {
        return std::unexpected(target.error());
    }
    const auto visual = visual_of(world, args, *target);
    if (!visual) {
        return std::unexpected(visual.error());
    }
    ClipPlayback playback = ClipPlayback::loop(*clip);
    playback.speed = *speed;
    (*visual)->clips = {playback};
    return CommandOutcome::proceed();
}

CharacterOutfit outfit_of(World& world, Entity entity) {
    const auto* outfit = world.try_get<CharacterOutfit>(entity);
    return outfit != nullptr ? *outfit : CharacterOutfit{};
}

CommandResult attach_command(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(3); !counted) {
        return std::unexpected(counted.error());
    }
    const auto model = args.parse<std::string>(1, "model");
    if (!model) {
        return std::unexpected(model.error());
    }
    const auto mount = args.parse<std::string>(2, "joint");
    if (!mount) {
        return std::unexpected(mount.error());
    }
    const auto target = target_of(world, args, 3);
    if (!target) {
        return std::unexpected(target.error());
    }
    CharacterOutfit outfit = outfit_of(world, target->entity);
    outfit.attachments.push_back(
        {.model = *model,
         .mount = *mount == "skinned" ? AttachmentMount{}
                                      : AttachmentMount{.kind = AttachmentMount::Kind::Joint, .joint = *mount}});
    world.add<CharacterOutfit>(target->entity, std::move(outfit));
    return CommandOutcome::proceed();
}

CommandResult hide_part_command(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(2); !counted) {
        return std::unexpected(counted.error());
    }
    const auto part = args.parse<std::string>(1, "part");
    if (!part) {
        return std::unexpected(part.error());
    }
    const auto target = target_of(world, args, 2);
    if (!target) {
        return std::unexpected(target.error());
    }
    CharacterOutfit outfit = outfit_of(world, target->entity);
    if (std::ranges::find(outfit.hidden_parts, *part) == outfit.hidden_parts.end()) {
        outfit.hidden_parts.push_back(*part);
    }
    world.add<CharacterOutfit>(target->entity, std::move(outfit));
    return CommandOutcome::proceed();
}

CommandResult clear_outfit_command(World& world, const CommandArgs& args) {
    const auto target = target_of(world, args, 1);
    if (!target) {
        return std::unexpected(target.error());
    }
    if (world.has<CharacterOutfit>(target->entity)) {
        world.remove<CharacterOutfit>(target->entity);
    }
    return CommandOutcome::proceed();
}

CommandResult assert_visual_ready_command(World& world, const CommandArgs& args) {
    const auto target = target_of(world, args, 1);
    if (!target) {
        return std::unexpected(target.error());
    }
    const auto* built = world.try_get<BuiltVisual>(target->entity);
    if (built != nullptr && world.is_alive(built->child) && (!built->model || world.has<ModelInstance>(built->child))) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("the visual of `" + target->name + "` is not ready"));
}

/// Rust's `{:?}` of a list of names.
std::string name_list_text(const std::vector<std::string>& names) {
    std::string out = "[";
    for (const std::string& name : names) {
        out += (out.size() == 1 ? "\"" : ", \"") + name + "\"";
    }
    return out + "]";
}

CommandResult assert_outfit_ready_command(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(2); !counted) {
        return std::unexpected(counted.error());
    }
    const auto count = args.parse<std::uint32_t>(1, "pieces");
    if (!count) {
        return std::unexpected(count.error());
    }
    const auto target = target_of(world, args, 2);
    if (!target) {
        return std::unexpected(target.error());
    }
    const CharacterOutfit wanted = outfit_of(world, target->entity);
    const auto* built = world.try_get<BuiltOutfit>(target->entity);
    if (built == nullptr) {
        // A character wearing nothing has zero pieces.
        if (*count == 0 && wanted == CharacterOutfit{}) {
            return CommandOutcome::proceed();
        }
        return std::unexpected(args.failure("`" + target->name + "` has no outfit built"));
    }
    std::size_t bound = 0;
    std::size_t spawned = 0;
    for (const Entity piece : built->pieces) {
        spawned += piece.is_null() ? 0 : 1;
        const OutfitPiece* state = world.is_alive(piece) ? world.try_get<OutfitPiece>(piece) : nullptr;
        bound += state != nullptr && state->bound ? 1 : 0;
    }
    if (spawned != *count || bound != *count || built->hidden_names != wanted.hidden_parts) {
        return std::unexpected(args.failure(std::format(
            "the outfit of `{}` has {} pieces, {} bound, hidden parts {} of {}; expected {} bound", target->name,
            spawned, bound, name_list_text(built->hidden_names), name_list_text(wanted.hidden_parts), *count)));
    }
    return CommandOutcome::proceed();
}

CommandResult assert_part_hidden_command(World& world, const CommandArgs& args) {
    if (const auto counted = args.expect_count(3); !counted) {
        return std::unexpected(counted.error());
    }
    const auto part = args.parse<std::string>(1, "part");
    if (!part) {
        return std::unexpected(part.error());
    }
    const auto expected = args.parse<bool>(2, "hidden");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto target = target_of(world, args, 3);
    if (!target) {
        return std::unexpected(target.error());
    }
    const Entity visual = visual_child_of(world, target->entity);
    if (visual.is_null()) {
        return std::unexpected(args.failure("`" + target->name + "` has no visual built"));
    }
    const NodeMap nodes = model_nodes(world, visual);
    const auto node = nodes.find(*part);
    if (node == nodes.end()) {
        return std::unexpected(args.failure("the model of `" + target->name + "` has no part `" + *part +
                                            "` (its nodes: " + node_list(nodes) + ")"));
    }
    const bool hidden = world.has<HiddenByOutfit>(node->second);
    if (hidden != *expected) {
        return std::unexpected(
            args.failure("part `" + *part + "` of `" + target->name + "` is " + (hidden ? "hidden" : "shown")));
    }
    return CommandOutcome::proceed();
}

void install_once(engine_api::App& app, bool draws) {
    const auto command = [&app](const char* id, const char* usage, auto* handler) {
        engine_api::register_command(app, id, usage, handler);
    };
    command("visual.set_character", "visual.set_character <name> <model|shape> <scale> <offset_y> <yaw>",
            &set_character_command);
    command("visual.use_clips", "visual.use_clips <name> <path>", &use_clips_command);
    command("visual.play", "visual.play <name> <clip> <speed>", &play_command);
    command("visual.attach", "visual.attach <name> <model> <joint|skinned>", &attach_command);
    command("visual.hide_part", "visual.hide_part <name> <part>", &hide_part_command);
    command("visual.clear_outfit", "visual.clear_outfit <name>", &clear_outfit_command);
    command("assert.visual_ready", "assert.visual_ready <name>", &assert_visual_ready_command);
    command("assert.outfit_ready", "assert.outfit_ready <name> <pieces>", &assert_outfit_ready_command);
    command("assert.part_hidden", "assert.part_hidden <name> <part> <true|false>", &assert_part_hidden_command);
    if (!draws) {
        return;
    }
    app.add_system(Schedule::Update, engine_api::system_desc(std::string(build_visuals_system), &build_visuals));
    app.add_system(Schedule::Update, engine_api::system_desc(std::string(build_outfits_system), &build_outfits,
                                                             {std::string(build_rigs_system)}));
}

}  // namespace

engine_api::Entity visual_child_of(World& world, Entity owner) {
    const auto* built = world.try_get<BuiltVisual>(owner);
    return built != nullptr && world.is_alive(built->child) ? built->child : Entity{};
}

void install_characters(engine_api::App& app, bool draws) {
    app.install("engine.characters", &install_once, draws);
}

}  // namespace retreat::engine_animation
