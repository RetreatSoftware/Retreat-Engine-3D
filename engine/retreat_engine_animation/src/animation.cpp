#include "retreat_engine_animation/animation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <set>
#include <utility>

#include "retreat_coresdk_math/quat.hpp"
#include "retreat_engine_animation/character.hpp"
#include "retreat_engine_animation/pose.hpp"
#include "retreat_engine_api/command_names.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/float_text.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/asset_commands.hpp"
#include "retreat_engine_core/asset_paths.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"

namespace retreat::engine_animation {

using engine_api::AnimationPlayback;
using engine_api::AnimationSetup;
using engine_api::ClipPlayback;
using engine_api::CommandArgs;
using engine_api::CommandError;
using engine_api::CommandOutcome;
using engine_api::CommandResult;
using engine_api::Entity;
using engine_api::Schedule;
using engine_api::World;
using engine_assets::ModelData;
using engine_assets::ModelInstance;
using engine_core::PendingCommandWork;

namespace {

constexpr float time_tolerance = 1.0e-3F;
constexpr std::array<std::string_view, 2> model_extensions{"glb", "gltf"};

/// On a model whose setup names a clip file.
struct ClipsFile {
    std::string path{};
    std::shared_ptr<engine_assets::ModelSlot> slot{};
};

/// On a model whose rig cannot be built because its files do not match (reported once, until the setup changes).
struct RigFailed {
    AnimationSetup setup{};
};

/// A resource: the clip files the script waits for.
struct PendingClips {
    struct Load {
        std::shared_ptr<engine_assets::ModelSlot> slot{};
        std::uint64_t epoch = 0;
    };
    std::vector<Load> loads{};
};

/// Why a rig cannot be built: still waiting for something, or a real mismatch.
struct RigProblem {
    bool waiting = false;
    std::string message{};
};

std::unexpected<RigProblem> waiting(std::string message) {
    return std::unexpected(RigProblem{.waiting = true, .message = std::move(message)});
}

std::unexpected<RigProblem> mismatch(std::string message) {
    return std::unexpected(RigProblem{.waiting = false, .message = std::move(message)});
}

/// The data of the file `setup` plays clips from (loading it, with the script held, when it names one).
std::expected<std::shared_ptr<const ModelData>, RigProblem> clip_data(World& world, Entity model,
                                                                      const AnimationSetup& setup) {
    const ModelInstance* instance = world.try_get<ModelInstance>(model);
    if (instance == nullptr) {
        if (!engine_assets::is_model_loading(world, model)) {
            return mismatch("the entity is not a glTF model made by `model.spawn`");
        }
        return waiting("its glTF file has not finished loading");
    }
    if (!setup.clips_from) {
        return instance->data;
    }
    const ClipsFile* file = world.try_get<ClipsFile>(model);
    if (file == nullptr || file->path != *setup.clips_from) {
        auto& server = world.resource<engine_assets::AssetServer>();
        const auto location = engine_core::resolve_asset_location(*setup.clips_from, "glTF clip file", model_extensions,
                                                                  server.has_file_system());
        if (!location) {
            return mismatch(location.error().message);
        }
        const std::shared_ptr<engine_assets::ModelSlot> slot = server.request_model(location->path);
        if (slot->state == engine_assets::AssetState::Loading) {
            auto& pending = world.resource<PendingCommandWork>();
            pending.start();
            world.resource<PendingClips>().loads.push_back({.slot = slot, .epoch = pending.epoch()});
        }
        world.add<ClipsFile>(model, ClipsFile{.path = *setup.clips_from, .slot = slot});
        file = world.try_get<ClipsFile>(model);
    }
    switch (file->slot->state) {
        case engine_assets::AssetState::Loading:
            return waiting("its clip file has not finished loading");
        case engine_assets::AssetState::Failed:
            return mismatch("its clip file could not load: " + file->slot->error);
        case engine_assets::AssetState::Ready:
            break;
    }
    return file->slot->data;
}

/// The model's own node entities by file node index (an outfit's pieces belong to their own root).
std::vector<Entity> model_nodes(World& world, Entity model, std::size_t count) {
    std::vector<Entity> nodes(count);
    std::vector<Entity> pending = world.children_of(model);
    while (!pending.empty()) {
        const Entity entity = pending.back();
        pending.pop_back();
        const engine_assets::GltfNode* node = world.try_get<engine_assets::GltfNode>(entity);
        if (node != nullptr && node->model == model && node->index < count) {
            nodes[node->index] = entity;
        }
        const std::vector<Entity> children = world.children_of(entity);
        pending.insert(pending.end(), children.begin(), children.end());
    }
    return nodes;
}

void apply_node_pose(World& world, Entity entity, const NodePose& pose) {
    auto* transform = world.try_get<engine_api::Transform>(entity);
    if (transform == nullptr) {
        return;
    }
    if (const auto& t = pose.translation) {
        transform->translation = {(*t)[0], (*t)[1], (*t)[2]};
    }
    if (const auto& r = pose.rotation) {
        transform->rotation = {(*r)[0], (*r)[1], (*r)[2], (*r)[3]};
    }
    if (const auto& v = pose.scale) {
        transform->scale = {(*v)[0], (*v)[1], (*v)[2]};
    }
}

/// Bit `k` of a node: named by mask `k`. Fails naming mask joints the model lacks.
std::expected<std::vector<std::uint32_t>, RigProblem> mask_bits(const ModelData& clips,
                                                                const std::vector<Entity>& targets,
                                                                const ModelData& own, const AnimationSetup& setup) {
    std::set<std::string_view> names;
    for (const engine_assets::ModelNode& node : own.nodes) {
        names.insert(node.name);
    }
    std::vector<std::uint32_t> bits(targets.size(), 0);
    for (std::size_t k = 0; k < setup.masks.size(); ++k) {
        const engine_api::BoneMask& mask = setup.masks[k];
        std::string missing;
        for (const std::string& joint : mask.joints) {
            if (!names.contains(joint)) {
                missing += (missing.empty() ? "" : ", ") + joint;
            }
        }
        if (!missing.empty()) {
            return mismatch("bone mask `" + mask.name + "` names joints the model does not have: " + missing);
        }
        const std::set<std::string_view> wanted(mask.joints.begin(), mask.joints.end());
        for (std::size_t node = 0; node < targets.size(); ++node) {
            if (!targets[node].is_null() && wanted.contains(clips.nodes[node].name)) {
                bits[node] |= 1U << k;
            }
        }
    }
    return bits;
}

/// Builds the rig of `model` if it has none (or its setup changed).
std::expected<void, RigProblem> ensure_rig(World& world, Entity model) {
    const AnimationSetup* declared = world.try_get<AnimationSetup>(model);
    const AnimationSetup setup = declared != nullptr ? *declared : AnimationSetup{};
    if (const AnimationRig* rig = world.try_get<AnimationRig>(model); rig != nullptr && rig->setup == setup) {
        return {};
    }
    if (const auto valid = setup.validate(); !valid) {
        return mismatch(valid.error());
    }
    const auto clips = clip_data(world, model, setup);
    if (!clips) {
        return std::unexpected(clips.error());
    }
    const ModelInstance* instance = world.try_get<ModelInstance>(model);
    if (instance == nullptr) {
        return waiting("its glTF file has not finished loading");
    }
    const ModelData& own = *instance->data;
    const ModelData& source = **clips;
    if (source.animations.empty()) {
        return mismatch("its glTF file has no named animation clips");
    }
    const std::vector<Entity> nodes = model_nodes(world, model, own.nodes.size());
    std::vector<Entity> targets(source.nodes.size());
    std::vector<std::pair<std::size_t, Entity>> twins;
    if (&source == &own) {
        targets = nodes;
    } else {
        const auto matched = match_clip_nodes(own, source);
        if (!matched) {
            return mismatch(matched.error());
        }
        for (std::size_t i = 0; i < source.nodes.size(); ++i) {
            // Nodes with one path are one animation target (Bevy's): the clip moves all of them.
            for (const std::uint32_t found : (*matched)[i]) {
                if (targets[i].is_null()) {
                    targets[i] = nodes[found];
                } else {
                    twins.emplace_back(i, nodes[found]);
                }
            }
        }
        for (const engine_assets::ModelAnimation& clip : source.animations) {
            std::set<std::uint32_t> unknown;
            for (const engine_assets::AnimationChannel& channel : clip.channels) {
                if (targets[channel.node].is_null()) {
                    unknown.insert(channel.node);
                }
            }
            if (!unknown.empty()) {
                return mismatch("clip `" + clip.name + "` moves " + std::to_string(unknown.size()) +
                                " nodes the model does not have (the clip file's node names and tree must match "
                                "the model's)");
            }
        }
    }
    auto bits = mask_bits(source, targets, own, setup);
    if (!bits) {
        return std::unexpected(bits.error());
    }
    AnimationRig rig{.clips = *clips,
                     .targets = std::move(targets),
                     .twins = std::move(twins),
                     .node_masks = std::move(*bits),
                     .setup = setup};
    for (std::size_t i = 0; i < source.animations.size(); ++i) {
        rig.names.emplace(source.animations[i].name, i);
    }
    if (const AnimationRig* old = world.try_get<AnimationRig>(model)) {
        rig.times = old->times;
    }
    world.add<AnimationRig>(model, std::move(rig));
    return {};
}

std::string clip_names(const AnimationRig& rig) {
    std::string out;
    for (const auto& [name, index] : rig.names) {
        out += (out.empty() ? "" : ", ") + name;
    }
    return out;
}

std::string mask_names(const AnimationRig& rig) {
    std::string out;
    for (const engine_api::BoneMask& mask : rig.setup.masks) {
        out += (out.empty() ? "" : ", ") + mask.name;
    }
    return out.empty() ? "(none)" : out;
}

float duration_of(const AnimationRig& rig, const std::string& clip) {
    const auto found = rig.names.find(clip);
    return found == rig.names.end() ? 0.0F : rig.clips->animations[found->second].duration;
}

std::vector<Entity> named_holders(World& world, std::vector<Entity> holders) {
    // By name, so failures and writes do not depend on storage order.
    std::ranges::stable_sort(holders, {}, [&world](Entity entity) { return world.name_of(entity).value_or(""); });
    return holders;
}

// ---- systems ----

void wait_for_clips(World& world) {
    auto& pending = world.resource<PendingCommandWork>();
    std::erase_if(world.resource<PendingClips>().loads, [&pending](const PendingClips::Load& load) {
        if (load.slot->state == engine_assets::AssetState::Loading) {
            return false;
        }
        if (load.epoch == pending.epoch()) {
            pending.finish();
        }
        return true;
    });
}

/// Builds the rig of every model that has none yet (or whose setup changed). A mismatch fails the script once.
void build_rigs(World& world) {
    for (const Entity model : named_holders(world, world.holders_of<ModelInstance>())) {
        const AnimationSetup* declared = world.try_get<AnimationSetup>(model);
        const AnimationSetup setup = declared != nullptr ? *declared : AnimationSetup{};
        const AnimationRig* rig = world.try_get<AnimationRig>(model);
        const RigFailed* failed = world.try_get<RigFailed>(model);
        if ((rig != nullptr && rig->setup == setup) || (failed != nullptr && failed->setup == setup)) {
            continue;
        }
        // A model without clips of its own is fine until someone animates it.
        const ModelInstance* instance = world.try_get<ModelInstance>(model);
        if (!setup.clips_from && setup.masks.empty() && instance->data->animations.empty()) {
            continue;
        }
        const auto built = ensure_rig(world, model);
        if (!built && !built.error().waiting) {
            const std::string message = "model `" + std::string(world.name_of(model).value_or("")) +
                                        "` cannot animate: " + built.error().message;
            engine_core::log_error(world, message);
            world.add<RigFailed>(model, RigFailed{.setup = setup});
            engine_core::fail_running_script(world, message);
        }
    }
}

/// Advances each listed clip by one tick, ends finished one-shots and drops (failing the script) unknown clips.
void advance_clips(World& world) {
    // Poses are not rewound by a client's correction, so its replay must not advance them again.
    if (world.resource<const engine_api::TickContext>().kind == engine_api::TickKind::Replay) {
        return;
    }
    const float tick = static_cast<float>(world.resource<const engine_api::FixedTime>().timestep_ns()) * 1.0e-9F;
    for (const Entity model : named_holders(world, world.holders_of<AnimationRig>())) {
        auto* playback = world.try_get<AnimationPlayback>(model);
        if (playback == nullptr) {
            continue;
        }
        auto& rig = world.get<AnimationRig>(model);
        std::vector<std::string> unknown;
        std::vector<std::string> finished;
        for (const ClipPlayback& clip : playback->clips) {
            if (!rig.names.contains(clip.clip) || !rig.setup.layer_of(clip.mask)) {
                unknown.push_back(clip.clip);
                continue;
            }
            float& time = rig.times[clip.clip];
            time = clip.time ? *clip.time : time + (tick * clip.speed);
            if (one_shot_finished(clip, time, duration_of(rig, clip.clip))) {
                finished.push_back(clip.clip);
            }
        }
        if (!unknown.empty()) {
            std::string listed;
            for (const std::string& clip : unknown) {
                listed += (listed.empty() ? "`" : ", `") + clip + "`";
            }
            const std::string message = "model `" + std::string(world.name_of(model).value_or("")) +
                                        "` has no animation clip or mask for " + listed +
                                        "; its clips: " + clip_names(rig) + "; its masks: " + mask_names(rig);
            engine_core::log_error(world, message);
            engine_core::fail_running_script(world, message);
        }
        const auto in = [](const std::vector<std::string>& list, const std::string& clip) {
            return std::ranges::find(list, clip) != list.end();
        };
        // A finished one-shot leaves the list but keeps its last pose.
        std::erase_if(playback->clips,
                      [&](const ClipPlayback& clip) { return in(unknown, clip.clip) || in(finished, clip.clip); });
        std::erase_if(rig.times, [&](const auto& entry) {
            return !in(finished, entry.first) &&
                   std::ranges::none_of(playback->clips,
                                        [&entry](const ClipPlayback& clip) { return clip.clip == entry.first; });
        });
    }
}

/// Writes the pose of every playing model into its nodes' local transforms.
void apply_poses(World& world) {
    const auto& fixed = world.resource<const engine_api::FixedTime>();
    const float overstep = static_cast<float>(fixed.overstep_ns()) * 1.0e-9F;
    for (const Entity model : world.holders_of<AnimationRig>()) {
        const AnimationPlayback* playback = world.try_get<AnimationPlayback>(model);
        if (playback == nullptr || playback->clips.empty()) {
            continue;
        }
        const AnimationRig& rig = world.get<AnimationRig>(model);
        const std::vector<LayerWeight> weights = layer_weights(playback->clips, rig.setup);
        // In clip-name order, the order of the blend.
        std::map<std::string_view, PlayingClip> playing;
        for (std::size_t i = 0; i < playback->clips.size(); ++i) {
            const ClipPlayback& clip = playback->clips[i];
            const auto found = rig.names.find(clip.clip);
            if (found == rig.names.end()) {
                continue;
            }
            const engine_assets::ModelAnimation& animation = rig.clips->animations[found->second];
            float time = 0.0F;
            if (clip.time) {
                time = *clip.time;
            } else {
                const auto clock = rig.times.find(clip.clip);
                time = (clock != rig.times.end() ? clock->second : 0.0F) + (overstep * clip.speed);
            }
            playing.emplace(found->first, PlayingClip{.animation = &animation,
                                                      .time = clip_pose_time(time, animation.duration, clip.looping),
                                                      .layer = weights[i]});
        }
        std::vector<PlayingClip> ordered;
        ordered.reserve(playing.size());
        for (const auto& [name, clip] : playing) {
            ordered.push_back(clip);
        }
        const std::vector<NodePose> pose =
            blend_pose(ordered, rig.node_masks, rig.targets.size(), rig.setup.masks.size());
        for (std::size_t node = 0; node < pose.size(); ++node) {
            apply_node_pose(world, rig.targets[node], pose[node]);
        }
        for (const auto& [node, twin] : rig.twins) {
            apply_node_pose(world, twin, pose[node]);
        }
    }
}

// ---- commands ----

struct Model {
    std::string name{};
    Entity entity{};
};

/// The model named by argument 0, with its rig built and an `AnimationPlayback` present.
std::expected<Model, CommandError> model_with_rig(World& world, const CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "model");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    const auto built = ensure_rig(world, *entity);
    if (!built) {
        return std::unexpected(args.failure("model `" + *name + "` cannot animate: " + built.error().message));
    }
    if (!world.has<AnimationPlayback>(*entity)) {
        world.add<AnimationPlayback>(*entity);
    }
    return Model{.name = *name, .entity = *entity};
}

std::expected<void, CommandError> check_clips(const AnimationRig& rig, const CommandArgs& args,
                                              const std::vector<ClipPlayback>& clips) {
    for (const ClipPlayback& clip : clips) {
        if (!rig.names.contains(clip.clip)) {
            return std::unexpected(
                args.failure("this model has no animation clip `" + clip.clip + "`; its clips: " + clip_names(rig)));
        }
        if (!rig.setup.layer_of(clip.mask)) {
            return std::unexpected(args.failure("this model has no bone mask `" + clip.mask.value_or("") +
                                                "`; its masks: " + mask_names(rig)));
        }
    }
    return {};
}

/// Replaces the model's playback with `clips` and restarts every clip's time.
CommandResult set_playback(World& world, const CommandArgs& args, Entity entity, std::vector<ClipPlayback> clips) {
    AnimationPlayback playback{.clips = std::move(clips)};
    if (const auto valid = playback.validate(); !valid) {
        return std::unexpected(args.failure(valid.error()));
    }
    auto& rig = world.get<AnimationRig>(entity);
    if (const auto known = check_clips(rig, args, playback.clips); !known) {
        return std::unexpected(known.error());
    }
    rig.times.clear();
    world.add<AnimationPlayback>(entity, std::move(playback));
    return CommandOutcome::proceed();
}

std::expected<bool, CommandError> parse_looping(const CommandArgs& args, std::size_t index) {
    const auto mode = args.parse<std::string>(index, "once|loop");
    if (!mode) {
        return std::unexpected(mode.error());
    }
    if (*mode != "once" && *mode != "loop") {
        return std::unexpected(args.failure("<once|loop> must be `once` or `loop`, got `" + *mode + "`"));
    }
    return *mode == "loop";
}

CommandResult list_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    const AnimationRig& rig = world.get<AnimationRig>(model->entity);
    for (const auto& [clip, index] : rig.names) {
        engine_core::log_info(world, std::format("model `{}` clip `{}`: {:.3f} s", model->name, clip,
                                                 rig.clips->animations[index].duration));
    }
    engine_core::log_info(world, "model `" + model->name + "` masks: " + mask_names(rig));
    return CommandOutcome::proceed();
}

CommandResult play_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto clip = args.parse<std::string>(1, "clip");
    if (!clip) {
        return std::unexpected(clip.error());
    }
    const auto looping = parse_looping(args, 2);
    if (!looping) {
        return std::unexpected(looping.error());
    }
    const auto speed = args.parse<float>(3, "speed");
    if (!speed) {
        return std::unexpected(speed.error());
    }
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    return set_playback(world, args, model->entity, {{.clip = *clip, .speed = *speed, .looping = *looping}});
}

CommandResult blend_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(4); !count) {
        return std::unexpected(count.error());
    }
    const auto first = args.parse<std::string>(1, "clipA");
    if (!first) {
        return std::unexpected(first.error());
    }
    const auto second = args.parse<std::string>(2, "clipB");
    if (!second) {
        return std::unexpected(second.error());
    }
    const auto weight = args.parse<float>(3, "weightB");
    if (!weight) {
        return std::unexpected(weight.error());
    }
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    return set_playback(world, args, model->entity,
                        {{.clip = *first, .weight = 1.0F - *weight, .looping = true},
                         {.clip = *second, .weight = *weight, .looping = true}});
}

CommandResult layer_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(6); !count) {
        return std::unexpected(count.error());
    }
    const auto clip = args.parse<std::string>(1, "clip");
    if (!clip) {
        return std::unexpected(clip.error());
    }
    const auto mask = args.parse<std::string>(2, "base|mask");
    if (!mask) {
        return std::unexpected(mask.error());
    }
    const auto weight = args.parse<float>(3, "weight");
    if (!weight) {
        return std::unexpected(weight.error());
    }
    const auto looping = parse_looping(args, 4);
    if (!looping) {
        return std::unexpected(looping.error());
    }
    const auto speed = args.parse<float>(5, "speed");
    if (!speed) {
        return std::unexpected(speed.error());
    }
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    ClipPlayback entry{.clip = *clip, .weight = *weight, .speed = *speed, .looping = *looping};
    if (*mask != "base") {
        entry.mask = *mask;
    }
    AnimationPlayback playback = world.get<AnimationPlayback>(model->entity);
    const auto listed = std::ranges::find(playback.clips, *clip, &ClipPlayback::clip);
    if (listed != playback.clips.end()) {
        *listed = std::move(entry);
    } else {
        playback.clips.push_back(std::move(entry));
    }
    if (const auto valid = playback.validate(); !valid) {
        return std::unexpected(args.failure(valid.error()));
    }
    if (const auto known = check_clips(world.get<AnimationRig>(model->entity), args, playback.clips); !known) {
        return std::unexpected(known.error());
    }
    world.add<AnimationPlayback>(model->entity, std::move(playback));
    return CommandOutcome::proceed();
}

CommandResult set_time_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto clip = args.parse<std::string>(1, "clip");
    if (!clip) {
        return std::unexpected(clip.error());
    }
    const auto seconds = args.parse<float>(2, "seconds");
    if (!seconds) {
        return std::unexpected(seconds.error());
    }
    if (!(std::isfinite(*seconds) && *seconds >= 0.0F)) {
        return std::unexpected(args.failure("seconds must be 0 or more, got " + engine_api::float_text(*seconds)));
    }
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    auto& playback = world.get<AnimationPlayback>(model->entity);
    const auto listed = std::ranges::find(playback.clips, *clip, &ClipPlayback::clip);
    if (listed == playback.clips.end()) {
        return std::unexpected(args.failure("model `" + model->name + "` is not playing `" + *clip + "`"));
    }
    listed->time = *seconds;
    return CommandOutcome::proceed();
}

/// The model named by argument 0 and its setup (the default when it has none).
std::expected<std::pair<Entity, AnimationSetup>, CommandError> model_setup(World& world, const CommandArgs& args) {
    const auto name = args.parse<std::string>(0, "model");
    if (!name) {
        return std::unexpected(name.error());
    }
    const auto entity = engine_api::find_unique_entity_by_name(world, args, *name);
    if (!entity) {
        return std::unexpected(entity.error());
    }
    if (!world.has<ModelInstance>(*entity)) {
        return std::unexpected(args.failure("`" + *name + "` is not a glTF model made by `model.spawn`"));
    }
    const AnimationSetup* setup = world.try_get<AnimationSetup>(*entity);
    return std::pair{*entity, setup != nullptr ? *setup : AnimationSetup{}};
}

CommandResult use_clips_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto path = args.parse<std::string>(1, "path");
    if (!path) {
        return std::unexpected(path.error());
    }
    auto model = model_setup(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    model->second.clips_from = *path;
    world.add<AnimationSetup>(model->first, std::move(model->second));
    return CommandOutcome::proceed();
}

CommandResult mask_command(World& world, const CommandArgs& args) {
    const auto joints = args.rest(2);
    if (joints.empty()) {
        return std::unexpected(args.failure("name at least one joint after the mask"));
    }
    const auto mask = args.parse<std::string>(1, "mask");
    if (!mask) {
        return std::unexpected(mask.error());
    }
    auto model = model_setup(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    std::vector<engine_api::BoneMask>& masks = model->second.masks;
    std::erase_if(masks, [&mask](const engine_api::BoneMask& listed) { return listed.name == *mask; });
    masks.push_back({.name = *mask, .joints = {joints.begin(), joints.end()}});
    if (const auto valid = model->second.validate(); !valid) {
        return std::unexpected(args.failure(valid.error()));
    }
    world.add<AnimationSetup>(model->first, std::move(model->second));
    return CommandOutcome::proceed();
}

CommandResult stop_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    return set_playback(world, args, model->entity, {});
}

CommandResult assert_ready_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(1); !count) {
        return std::unexpected(count.error());
    }
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    return CommandOutcome::proceed();
}

struct Listed {
    ClipPlayback clip{};
    float time = 0.0F;
    float duration = 0.0F;
};

std::expected<Listed, CommandError> listed_clip(World& world, const CommandArgs& args, const std::string& clip) {
    const auto model = model_with_rig(world, args);
    if (!model) {
        return std::unexpected(model.error());
    }
    const AnimationPlayback& playback = world.get<AnimationPlayback>(model->entity);
    const AnimationRig& rig = world.get<AnimationRig>(model->entity);
    const auto found = std::ranges::find(playback.clips, clip, &ClipPlayback::clip);
    if (found == playback.clips.end()) {
        std::string listed;
        for (const ClipPlayback& other : playback.clips) {
            listed += (listed.empty() ? "" : ", ") + other.clip;
        }
        return std::unexpected(args.failure("model `" + model->name + "` is not playing `" + clip +
                                            "`; playing: " + (listed.empty() ? "(nothing)" : listed)));
    }
    const auto clock = rig.times.find(clip);
    const float time = found->time ? *found->time : (clock != rig.times.end() ? clock->second : 0.0F);
    return Listed{.clip = *found, .time = time, .duration = duration_of(rig, clip)};
}

CommandResult assert_playing_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(2); !count) {
        return std::unexpected(count.error());
    }
    const auto clip = args.parse<std::string>(1, "clip");
    if (!clip) {
        return std::unexpected(clip.error());
    }
    if (const auto found = listed_clip(world, args, *clip); !found) {
        return std::unexpected(found.error());
    }
    return CommandOutcome::proceed();
}

CommandResult assert_time_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto clip = args.parse<std::string>(1, "clip");
    if (!clip) {
        return std::unexpected(clip.error());
    }
    const auto expected = args.parse<float>(2, "seconds");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto found = listed_clip(world, args, *clip);
    if (!found) {
        return std::unexpected(found.error());
    }
    const float actual = clip_pose_time(found->time, found->duration, found->clip.looping);
    if (std::abs(actual - *expected) <= time_tolerance) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("clip `" + *clip + "` is at " + engine_api::float_text(actual) +
                                        " s, expected " + engine_api::float_text(*expected) + " s (tolerance " +
                                        engine_api::float_text(time_tolerance) + ")"));
}

CommandResult assert_weight_command(World& world, const CommandArgs& args) {
    if (const auto count = args.expect_count(3); !count) {
        return std::unexpected(count.error());
    }
    const auto clip = args.parse<std::string>(1, "clip");
    if (!clip) {
        return std::unexpected(clip.error());
    }
    const auto expected = args.parse<float>(2, "weight");
    if (!expected) {
        return std::unexpected(expected.error());
    }
    const auto found = listed_clip(world, args, *clip);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (std::abs(found->clip.weight - *expected) <= time_tolerance) {
        return CommandOutcome::proceed();
    }
    return std::unexpected(args.failure("clip `" + *clip + "` has weight " +
                                        engine_api::float_text(found->clip.weight) + ", expected " +
                                        engine_api::float_text(*expected)));
}

void install_once(engine_api::App& app, bool draws_looks) {
    app.world().init_resource<PendingClips>();
    const auto command = [&app](const char* id, const char* usage, auto* handler) {
        engine_api::register_command(app, id, usage, handler);
    };
    command("animation.list", "animation.list <model>", &list_command);
    command("animation.play", "animation.play <model> <clip> <once|loop> <speed>", &play_command);
    command("animation.blend", "animation.blend <model> <clipA> <clipB> <weightB>", &blend_command);
    command("animation.layer", "animation.layer <model> <clip> <base|mask> <weight> <once|loop> <speed>",
            &layer_command);
    command("animation.set_time", "animation.set_time <model> <clip> <seconds>", &set_time_command);
    command("animation.use_clips", "animation.use_clips <model> <path>", &use_clips_command);
    command("animation.mask", "animation.mask <model> <mask> <joint...>", &mask_command);
    command("animation.stop", "animation.stop <model>", &stop_command);
    command("assert.animation_ready", "assert.animation_ready <model>", &assert_ready_command);
    command("assert.animation_playing", "assert.animation_playing <model> <clip>", &assert_playing_command);
    command("assert.animation_time", "assert.animation_time <model> <clip> <seconds>", &assert_time_command);
    command("assert.animation_weight", "assert.animation_weight <model> <clip> <weight>", &assert_weight_command);
    app.add_system(Schedule::PreUpdate, engine_api::system_desc("animation.wait_clips", &wait_for_clips,
                                                                {std::string(engine_assets::apply_loads_system)}));
    app.add_system(Schedule::Update,
                   engine_api::system_desc(std::string(build_rigs_system), &build_rigs,
                                           draws_looks ? std::vector<std::string>{std::string(build_visuals_system)}
                                                       : std::vector<std::string>{}));
    app.add_system(Schedule::Update,
                   engine_api::system_desc(std::string(pose_system), &apply_poses, {std::string(build_rigs_system)}));
    app.add_system(Schedule::FixedUpdate, engine_api::system_desc(std::string(advance_system), &advance_clips,
                                                                  {std::string(engine_core::command_script_set)}));
}

}  // namespace

void install_animation(engine_api::App& app, bool draws) {
    app.install("engine.animation", &install_once, draws);
    install_characters(app, draws);
}

}  // namespace retreat::engine_animation
