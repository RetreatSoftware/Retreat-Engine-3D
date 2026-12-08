//! Animation playback, engine side: maps the contract's `AnimationPlayback` onto Bevy's
//! `AnimationPlayer` + `AnimationGraph`, in this one file.
//!
//! Each model (an entity with `ModelGltf`) gets an `AnimationRig` once its glTF file and scene
//! are loaded: a graph with one node per clip of the file (clips sorted by name, so node order
//! never depends on hash order) attached to the scene's `AnimationPlayer`.
//!
//! **Time is ours, not Bevy's.** Every clip keeps its own time in the rig. `advance_clip_times`
//! (`FixedUpdate`) adds `fixed tick * speed`; `apply_animation_poses` (`Update`) writes the pose
//! time into Bevy's `ActiveAnimation` with speed 0, so Bevy's own real-time advance never moves
//! it. Fixed time is paused while a script waits (see `command_script.rs`), so a pose depends only
//! on the tick: same picture on every machine. In interactive play the pose adds the fixed
//! clock's `overstep` (the part of a tick already elapsed) so motion is smooth between ticks;
//! under a script the overstep is zero.
//!
//! **Layers and clip files** (contract `AnimationSetup`, read from the model entity when the rig is
//! built; a changed setup rebuilds it): the graph is a chain of blend nodes, one per bone mask,
//! with every clip present once per layer. The base layer's copies have no mask; layer `k`'s copies
//! are masked out of every joint not in mask `k` (Bevy mask group `k` = "not in mask k") and sit
//! beside the blend of everything below them, so a masked clip weighted by `masked_layer_weight`
//! replaces that share of the pose below on its joints only. A setup with `clips_from` loads that
//! glTF file and, when the model has no `AnimationPlayer` of its own (a skinned body without
//! animations), puts one on the model's node named like the clip file's animation root and gives
//! every node below it the `AnimationTargetId` of its path of glTF names (what Bevy's loader
//! computes for the clip file), so clips from the other file drive the body by joint name. A clip
//! that moves a node the model lacks fails the script.
//!
//! Commands (model found by its unique `Name`): `animation.list <model>`,
//! `animation.play <model> <clip> <once|loop> <speed>`, `animation.blend <model> <clipA> <clipB>
//! <weightB>`, `animation.stop <model>`, `assert.animation_playing <model> <clip>`,
//! `assert.animation_time <model> <clip> <seconds>`, `assert.animation_weight <model> <clip> <w>`,
//! `animation.use_clips <model> <path>`, `animation.mask <model> <mask> <joint...>`,
//! `animation.layer <model> <clip> <base|mask> <weight> <once|loop> <speed>` (adds or changes one
//! clip, keeping the others), `animation.set_time <model> <clip> <seconds>` (holds a listed clip at
//! that time: a frozen frame), `assert.animation_ready <model>`.

use std::collections::{BTreeMap, BTreeSet};

use bevy::animation::graph::{
    AnimationGraph, AnimationGraphHandle, AnimationMask, AnimationNodeIndex,
};
use bevy::animation::{AnimatedBy, AnimationClip, AnimationPlayer, AnimationTargetId};
use bevy::gltf::{Gltf, GltfNode};
use bevy::prelude::*;
use retreat_engine_api::{
    AnimationPlayback, AnimationSetup, AppCommandExt, BoneMask, ClipPlayback, CommandArgs,
    CommandError, CommandOutcome, CommandResult, NetReplaying, masked_layer_weight,
};

use crate::CommandScriptSystems;
use crate::asset_paths::{load_asset, resolve_asset_location};
use crate::command_script::fail_running_script;
use crate::entity_names::find_unique_entity_by_name;
use crate::model::{MODEL_FILE_EXTENSIONS, MODEL_NODE_NAME_SEPARATOR, ModelGltf, is_model_loading};
use crate::platform::HAS_FILE_SYSTEM;

/// How far `assert.animation_time` lets the time differ from the expected one, in seconds.
const TIME_TOLERANCE: f32 = 1.0e-3;
/// A clip that does not loop holds this far before its end (Bevy wraps a seek time equal to the
/// duration back to zero).
const END_HOLD_MARGIN: f32 = 1.0e-4;

/// Adds the animation mapping and the `animation.*` commands.
pub struct AnimationCommandsPlugin;

impl Plugin for AnimationCommandsPlugin {
    fn build(&self, app: &mut App) {
        app.register_command("animation.list", "animation.list <model>", list_command)
            .register_command(
                "animation.play",
                "animation.play <model> <clip> <once|loop> <speed>",
                play_command,
            )
            .register_command(
                "animation.blend",
                "animation.blend <model> <clipA> <clipB> <weightB>",
                blend_command,
            )
            .register_command(
                "animation.layer",
                "animation.layer <model> <clip> <base|mask> <weight> <once|loop> <speed>",
                layer_command,
            )
            .register_command(
                "animation.set_time",
                "animation.set_time <model> <clip> <seconds>",
                set_time_command,
            )
            .register_command(
                "animation.use_clips",
                "animation.use_clips <model> <path>",
                use_clips_command,
            )
            .register_command(
                "animation.mask",
                "animation.mask <model> <mask> <joint...>",
                mask_command,
            )
            .register_command("animation.stop", "animation.stop <model>", stop_command)
            .register_command(
                "assert.animation_ready",
                "assert.animation_ready <model>",
                assert_ready_command,
            )
            .register_command(
                "assert.animation_playing",
                "assert.animation_playing <model> <clip>",
                assert_playing_command,
            )
            .register_command(
                "assert.animation_time",
                "assert.animation_time <model> <clip> <seconds>",
                assert_time_command,
            )
            .register_command(
                "assert.animation_weight",
                "assert.animation_weight <model> <clip> <weight>",
                assert_weight_command,
            )
            .add_systems(
                Update,
                (build_animation_rigs, apply_animation_poses).chain(),
            )
            .add_systems(
                FixedUpdate,
                // After the script line of the tick, so a clip started by a line already advances
                // in that tick on every platform (no ambiguous system order).
                advance_clip_times.after(CommandScriptSystems),
            );
    }
}

/// What the engine built for one model: the graph nodes of each clip and each clip's own time.
#[derive(Component, Debug)]
pub(crate) struct AnimationRig {
    /// The scene's `AnimationPlayer` entity.
    player: Entity,
    /// Clip name -> its graph node in each layer (index 0 the base, `k` the k-th mask).
    nodes: BTreeMap<String, Vec<AnimationNodeIndex>>,
    /// Clip name -> length in seconds.
    durations: BTreeMap<String, f32>,
    /// Clip name -> time in seconds since the clip joined the playback list.
    times: BTreeMap<String, f32>,
    /// The setup the rig was built from (a changed setup rebuilds the rig).
    setup: AnimationSetup,
}

impl AnimationRig {
    /// A rig from already known parts (tests build one without a glTF file): one layer.
    #[cfg(test)]
    pub(crate) fn new(
        player: Entity,
        nodes: BTreeMap<String, AnimationNodeIndex>,
        durations: BTreeMap<String, f32>,
    ) -> Self {
        Self {
            player,
            nodes: nodes
                .into_iter()
                .map(|(name, node)| (name, vec![node]))
                .collect(),
            durations,
            times: BTreeMap::new(),
            setup: AnimationSetup::default(),
        }
    }

    fn clip_names(&self) -> String {
        self.nodes.keys().cloned().collect::<Vec<_>>().join(", ")
    }

    fn mask_names(&self) -> String {
        let names: Vec<&str> = self.setup.masks.iter().map(|m| m.name.as_str()).collect();
        if names.is_empty() {
            "(none)".to_string()
        } else {
            names.join(", ")
        }
    }
}

/// The time to show for a clip whose own time is `time`: looping clips wrap around their length,
/// others hold just before the end. Pure, so it is tested without an app.
pub(crate) fn clip_pose_time(time: f32, duration: f32, looping: bool) -> f32 {
    if duration <= 0.0 {
        return 0.0;
    }
    if looping {
        time.rem_euclid(duration)
    } else {
        time.clamp(0.0, (duration - END_HOLD_MARGIN).max(0.0))
    }
}

/// True when a clip that does not loop has played to its end on the engine's clock (a clip with
/// a caller's `time` never finishes: the caller decides when it leaves).
fn one_shot_finished(clip: &ClipPlayback, time: f32, duration: f32) -> bool {
    !clip.looping && clip.time.is_none() && time >= duration
}

/// The Bevy mask groups of each joint: group `k` holds every joint **not** in mask `k`, so a
/// layer-`k` clip node masked with group `k` moves only the joints of its mask. Fails naming
/// mask joints the model lacks. Pure.
pub(crate) fn mask_groups_of(
    joints: &[(AnimationTargetId, String)],
    masks: &[BoneMask],
) -> Result<Vec<(AnimationTargetId, Vec<u32>)>, String> {
    let names: BTreeSet<&str> = joints.iter().map(|(_, name)| name.as_str()).collect();
    for mask in masks {
        let missing: Vec<&str> = mask
            .joints
            .iter()
            .map(String::as_str)
            .filter(|joint| !names.contains(joint))
            .collect();
        if !missing.is_empty() {
            return Err(format!(
                "bone mask `{}` names joints the model does not have: {}",
                mask.name,
                missing.join(", ")
            ));
        }
    }
    Ok(joints
        .iter()
        .map(|(target, name)| {
            let groups = masks
                .iter()
                .enumerate()
                .filter(|(_, mask)| !mask.joints.iter().any(|joint| joint == name))
                .map(|(index, _)| index as u32)
                .collect();
            (*target, groups)
        })
        .collect())
}

/// A graph and each clip's node per layer.
pub(crate) type LayeredGraph = (AnimationGraph, BTreeMap<String, Vec<AnimationNodeIndex>>);

/// The layered graph: a chain of blends (the root holds the top layer), each layer's clip copies
/// beside the blend of the layers below.
pub(crate) fn build_layered_graph(
    clips: &[(String, Handle<AnimationClip>)],
    joints: &[(AnimationTargetId, String)],
    masks: &[BoneMask],
) -> Result<LayeredGraph, String> {
    let groups = mask_groups_of(joints, masks)?;
    let mut graph = AnimationGraph::new();
    // parents[k]: where layer k's clips go.
    let mut parents = vec![graph.root; masks.len() + 1];
    let mut current = graph.root;
    for layer in (1..=masks.len()).rev() {
        parents[layer] = current;
        current = graph.add_blend(1.0, current);
    }
    parents[0] = current;
    let mut nodes = BTreeMap::new();
    for (name, handle) in clips {
        let per_layer: Vec<AnimationNodeIndex> = (0..=masks.len())
            .map(|layer| {
                let mask: AnimationMask = if layer == 0 { 0 } else { 1 << (layer - 1) };
                graph.add_clip_with_mask(handle.clone(), mask, 1.0, parents[layer])
            })
            .collect();
        nodes.insert(name.clone(), per_layer);
    }
    for (target, target_groups) in groups {
        for group in target_groups {
            graph.add_target_to_mask_group(target, group);
        }
    }
    Ok((graph, nodes))
}

/// The entity under `root` (including it) that has an `AnimationPlayer`.
fn find_player(world: &World, root: Entity) -> Option<Entity> {
    let mut stack = vec![root];
    while let Some(entity) = stack.pop() {
        if world.get::<AnimationPlayer>(entity).is_some() {
            return Some(entity);
        }
        if let Some(children) = world.get::<Children>(entity) {
            stack.extend(children.iter());
        }
    }
    None
}

/// A node's name as written in its glTF file: the engine prefixes it with `<model>/`.
fn gltf_node_name<'a>(model_name: &str, name: &'a str) -> &'a str {
    name.strip_prefix(model_name)
        .and_then(|rest| rest.strip_prefix(MODEL_NODE_NAME_SEPARATOR))
        .unwrap_or(name)
}

/// Every joint (entity with an `AnimationTargetId`) under `model`, with its glTF name, sorted by
/// name.
fn joints_of(world: &World, model: Entity, model_name: &str) -> Vec<(AnimationTargetId, String)> {
    let mut found = Vec::new();
    let mut stack = vec![model];
    while let Some(entity) = stack.pop() {
        if let (Some(target), Some(name)) = (
            world.get::<AnimationTargetId>(entity),
            world.get::<Name>(entity),
        ) {
            found.push((
                *target,
                gltf_node_name(model_name, name.as_str()).to_string(),
            ));
        }
        if let Some(children) = world.get::<Children>(entity) {
            stack.extend(children.iter());
        }
    }
    found.sort_by(|left, right| left.1.cmp(&right.1));
    found
}

/// Gives the model's node named `root_name` (its glTF name) an `AnimationPlayer`, and every named
/// node at or below it the `AnimationTargetId` of its path of glTF names from it, as Bevy's loader
/// does for a file with animations. Returns the player entity.
pub(crate) fn bind_animation_targets(
    world: &mut World,
    model: Entity,
    model_name: &str,
    root_name: &str,
) -> Result<Entity, String> {
    let mut stack = vec![model];
    let mut root = None;
    while let Some(entity) = stack.pop() {
        if entity != model
            && world
                .get::<Name>(entity)
                .is_some_and(|name| gltf_node_name(model_name, name.as_str()) == root_name)
        {
            root = Some(entity);
            break;
        }
        if let Some(children) = world.get::<Children>(entity) {
            stack.extend(children.iter());
        }
    }
    let Some(root) = root else {
        return Err(format!(
            "the clip file's root node `{root_name}` is not in the model (the files must share \
             their node tree)"
        ));
    };
    let mut stack: Vec<(Entity, Vec<Name>)> = vec![(root, Vec::new())];
    while let Some((entity, mut path)) = stack.pop() {
        let Some(name) = world.get::<Name>(entity) else {
            continue;
        };
        path.push(Name::new(
            gltf_node_name(model_name, name.as_str()).to_string(),
        ));
        let target = AnimationTargetId::from_names(path.iter());
        world.entity_mut(entity).insert((target, AnimatedBy(root)));
        if let Some(children) = world.get::<Children>(entity) {
            for child in children.iter() {
                stack.push((child, path.clone()));
            }
        }
    }
    world.entity_mut(root).insert(AnimationPlayer::default());
    Ok(root)
}

/// On a model whose setup names a clip file: that file.
#[derive(Component, Debug)]
pub(crate) struct AnimationClipsFile {
    path: String,
    gltf: Handle<Gltf>,
}

/// The glTF file whose clips `model` plays: its own, or its setup's `clips_from` (loaded here).
fn clip_file_of(
    world: &mut World,
    model: Entity,
    setup: &AnimationSetup,
) -> Result<Handle<Gltf>, String> {
    let Some(own) = world.get::<ModelGltf>(model).map(|gltf| gltf.0.clone()) else {
        return Err("the entity is not a glTF model made by `model.spawn`".to_string());
    };
    let Some(path) = &setup.clips_from else {
        return Ok(own);
    };
    if let Some(file) = world.get::<AnimationClipsFile>(model)
        && &file.path == path
    {
        return Ok(file.gltf.clone());
    }
    let location = resolve_asset_location(
        path,
        "glTF clip file",
        &MODEL_FILE_EXTENSIONS,
        HAS_FILE_SYSTEM,
    )?;
    let outside = location.is_outside_asset_folder();
    let gltf: Handle<Gltf> = load_asset(
        world.resource::<AssetServer>(),
        location.into_asset_path(),
        outside,
    );
    world.entity_mut(model).insert(AnimationClipsFile {
        path: path.clone(),
        gltf: gltf.clone(),
    });
    Ok(gltf)
}

/// Why a rig cannot be built: still waiting for something, or a real mismatch to report.
enum RigProblem {
    Waiting(String),
    Mismatch(String),
}

impl RigProblem {
    fn message(self) -> String {
        match self {
            RigProblem::Waiting(message) | RigProblem::Mismatch(message) => message,
        }
    }
}

/// Builds the rig of `model` if it has none (or its setup changed).
fn ensure_rig(world: &mut World, model: Entity) -> Result<(), RigProblem> {
    use RigProblem::{Mismatch, Waiting};
    let setup = world
        .get::<AnimationSetup>(model)
        .cloned()
        .unwrap_or_default();
    if world
        .get::<AnimationRig>(model)
        .is_some_and(|rig| rig.setup == setup)
    {
        return Ok(());
    }
    setup.validate().map_err(Mismatch)?;
    let gltf_handle = clip_file_of(world, model, &setup).map_err(Mismatch)?;
    if is_model_loading(world, model) {
        return Err(Waiting(
            "its glTF file has not finished loading".to_string(),
        ));
    }
    let (clips, root_name) = {
        let Some(gltfs) = world.get_resource::<Assets<Gltf>>() else {
            return Err(Mismatch("the app has no glTF support".to_string()));
        };
        let Some(gltf) = gltfs.get(&gltf_handle) else {
            if let Some(bevy::asset::LoadState::Failed(error)) = world
                .resource::<AssetServer>()
                .get_load_state(gltf_handle.id())
            {
                return Err(Mismatch(format!("its clip file could not load: {error}")));
            }
            return Err(Waiting(
                "its clip file has not finished loading".to_string(),
            ));
        };
        let mut clips: Vec<(String, Handle<AnimationClip>)> = gltf
            .named_animations
            .iter()
            .map(|(name, handle)| (name.to_string(), handle.clone()))
            .collect();
        clips.sort_by(|(left, _), (right, _)| left.cmp(right));
        let root_name = world.get_resource::<Assets<GltfNode>>().and_then(|nodes| {
            gltf.nodes
                .iter()
                .filter_map(|handle| nodes.get(handle))
                .find(|node| node.is_animation_root)
                .map(|node| node.name.clone())
        });
        (clips, root_name)
    };
    if clips.is_empty() {
        return Err(Mismatch(
            "its glTF file has no named animation clips".to_string(),
        ));
    }
    let model_name = world
        .get::<Name>(model)
        .map_or(String::new(), |name| name.as_str().to_string());
    let player = match find_player(world, model) {
        Some(player) => player,
        None if setup.clips_from.is_some() => {
            let Some(root_name) = root_name else {
                return Err(Mismatch(
                    "its clip file has no animated node tree".to_string(),
                ));
            };
            bind_animation_targets(world, model, &model_name, &root_name).map_err(Mismatch)?
        }
        None => {
            return Err(Waiting(
                "its scene has not been spawned yet (no AnimationPlayer found)".to_string(),
            ));
        }
    };
    let joints = joints_of(world, model, &model_name);
    let mut durations = BTreeMap::new();
    {
        let known: BTreeSet<AnimationTargetId> = joints.iter().map(|(target, _)| *target).collect();
        let assets = world.resource::<Assets<AnimationClip>>();
        for (name, handle) in &clips {
            let Some(clip) = assets.get(handle) else {
                return Err(Waiting(format!("clip `{name}` has not loaded")));
            };
            let unknown = clip
                .curves()
                .keys()
                .filter(|target| !known.contains(target))
                .count();
            if setup.clips_from.is_some() && unknown > 0 {
                return Err(Mismatch(format!(
                    "clip `{name}` moves {unknown} nodes the model does not have (the clip file's \
                     node names and tree must match the model's)"
                )));
            }
            durations.insert(name.clone(), clip.duration());
        }
    }
    let (graph, nodes) = build_layered_graph(&clips, &joints, &setup.masks).map_err(Mismatch)?;
    let graph_handle = world.resource_mut::<Assets<AnimationGraph>>().add(graph);
    let times = world
        .get::<AnimationRig>(model)
        .map(|rig| rig.times.clone())
        .unwrap_or_default();
    if let Some(mut old_player) = world.get_mut::<AnimationPlayer>(player) {
        old_player.stop_all();
    }
    world
        .entity_mut(player)
        .insert(AnimationGraphHandle(graph_handle));
    world.entity_mut(model).insert(AnimationRig {
        player,
        nodes,
        durations,
        times,
        setup,
    });
    Ok(())
}

/// A model whose rig cannot be built because its files do not match (reported once).
#[derive(Component)]
struct RigFailureReported;

/// Builds the rig of every model that has none yet (or whose setup changed), as soon as its files
/// and scene are ready. A mismatch fails the running script once.
fn build_animation_rigs(world: &mut World) {
    let mut models = world.query_filtered::<(
        Entity,
        Option<&AnimationRig>,
        Option<&AnimationSetup>,
        Has<RigFailureReported>,
    ), (
        With<ModelGltf>,
        // A worn model has no clips of its own: it follows its character's joints.
        Without<crate::character_outfit::OutfitPiece>,
    )>();
    let waiting: Vec<Entity> = models
        .iter(world)
        .filter(|(_, rig, setup, reported)| {
            !reported
                && match rig {
                    None => true,
                    Some(rig) => rig.setup != setup.cloned().unwrap_or_default(),
                }
        })
        .map(|(entity, ..)| entity)
        .collect();
    for model in waiting {
        // Not ready yet is normal; commands report it when someone asks for the animation.
        if let Err(RigProblem::Mismatch(reason)) = ensure_rig(world, model) {
            let name = world
                .get::<Name>(model)
                .map_or(String::new(), |name| name.as_str().to_string());
            let message = format!("model `{name}` cannot animate: {reason}");
            error!("{message}");
            world.entity_mut(model).insert(RigFailureReported);
            fail_running_script(world, message);
        }
    }
}

/// Advances each listed clip by one fixed tick (a clip with a caller's `time` takes that time),
/// ends finished one-shots, and drops (with a script failure) clips the model cannot play.
fn advance_clip_times(
    mut commands: Commands,
    fixed_time: Res<Time<Fixed>>,
    replaying: Option<Res<NetReplaying>>,
    mut models: Query<(&Name, &mut AnimationPlayback, &mut AnimationRig)>,
) {
    // Poses are not rewound by a client's correction, so its replay must not advance them again.
    if replaying.is_some_and(|replaying| replaying.0) {
        return;
    }
    let tick = fixed_time.delta_secs();
    for (name, mut playback, mut rig) in &mut models {
        let mut unknown: Vec<String> = Vec::new();
        let mut finished: Vec<String> = Vec::new();
        for clip in &playback.clips {
            let Some(duration) = rig.durations.get(&clip.clip).copied() else {
                unknown.push(clip.clip.clone());
                continue;
            };
            if rig.setup.layer_of(clip.mask.as_deref()).is_none() {
                unknown.push(clip.clip.clone());
                continue;
            }
            let time = rig.times.entry(clip.clip.clone()).or_insert(0.0);
            match clip.time {
                Some(given) => *time = given,
                None => *time += tick * clip.speed,
            }
            if one_shot_finished(clip, *time, duration) {
                finished.push(clip.clip.clone());
            }
        }
        if !unknown.is_empty() {
            let message = format!(
                "model `{name}` has no animation clip or mask for {}; its clips: {}; its masks: {}",
                unknown
                    .iter()
                    .map(|clip| format!("`{clip}`"))
                    .collect::<Vec<_>>()
                    .join(", "),
                rig.clip_names(),
                rig.mask_names()
            );
            error!("{message}");
            commands.queue(move |world: &mut World| fail_running_script(world, message));
        }
        if !unknown.is_empty() || !finished.is_empty() {
            // A finished one-shot leaves the list but keeps its last pose (its time stays in the
            // rig until another clip replaces it).
            playback
                .clips
                .retain(|clip| !unknown.contains(&clip.clip) && !finished.contains(&clip.clip));
        }
        let listed: Vec<String> = playback
            .clips
            .iter()
            .map(|clip| clip.clip.clone())
            .collect();
        rig.times
            .retain(|clip, _| listed.contains(clip) || finished.contains(clip));
    }
}

/// Each listed clip's layer and the weight Bevy gets for its node there: base clips their own
/// weight, masked clips their share of their layer (`masked_layer_weight`). Pure.
pub(crate) fn node_weights(clips: &[ClipPlayback], setup: &AnimationSetup) -> Vec<(usize, f32)> {
    let layers: Vec<usize> = clips
        .iter()
        .map(|clip| setup.layer_of(clip.mask.as_deref()).unwrap_or(0))
        .collect();
    let mut layer_sums = vec![0.0_f32; setup.masks.len() + 1];
    for (clip, layer) in clips.iter().zip(&layers) {
        layer_sums[*layer] += clip.weight;
    }
    clips
        .iter()
        .zip(&layers)
        .map(|(clip, &layer)| {
            let weight = if layer == 0 {
                clip.weight
            } else {
                masked_layer_weight(clip.weight, layer_sums[layer])
            };
            (layer, weight)
        })
        .collect()
}

/// Writes the pose into Bevy's `AnimationPlayer`: listed clips play in their layer with their
/// weight at their pose time (speed 0 so Bevy never advances them), every other node stops.
fn apply_animation_poses(
    fixed_time: Res<Time<Fixed>>,
    models: Query<(&AnimationPlayback, &AnimationRig)>,
    mut players: Query<&mut AnimationPlayer>,
) {
    let overstep = fixed_time.overstep().as_secs_f32();
    for (playback, rig) in &models {
        let Ok(mut player) = players.get_mut(rig.player) else {
            continue;
        };
        let weights = node_weights(&playback.clips, &rig.setup);
        for (name, layer_nodes) in &rig.nodes {
            let listed = playback
                .clips
                .iter()
                .zip(&weights)
                .find(|(clip, _)| &clip.clip == name);
            for (layer, node) in layer_nodes.iter().enumerate() {
                match listed {
                    Some((clip, &(clip_layer, weight))) if clip_layer == layer => {
                        let duration = rig.durations.get(name).copied().unwrap_or(0.0);
                        let time = match clip.time {
                            Some(given) => given,
                            None => {
                                rig.times.get(name).copied().unwrap_or(0.0) + overstep * clip.speed
                            }
                        };
                        if !player.is_playing_animation(*node) {
                            player.play(*node);
                        }
                        if let Some(active) = player.animation_mut(*node) {
                            active
                                .set_weight(weight)
                                .set_speed(0.0)
                                .set_seek_time(clip_pose_time(time, duration, clip.looping));
                        }
                    }
                    _ => {
                        if player.is_playing_animation(*node) {
                            player.stop(*node);
                        }
                    }
                }
            }
        }
    }
}

/// The model named by argument 0, with its rig built (commands may run before the update that
/// would build it) and an `AnimationPlayback` present.
fn model_with_rig(world: &mut World, args: &CommandArgs) -> Result<(String, Entity), CommandError> {
    let name: String = args.parse(0, "model")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    ensure_rig(world, entity).map_err(|problem| {
        args.failure(format!(
            "model `{name}` cannot animate: {}",
            problem.message()
        ))
    })?;
    if world.get::<AnimationPlayback>(entity).is_none() {
        world
            .entity_mut(entity)
            .insert(AnimationPlayback::default());
    }
    Ok((name, entity))
}

/// Checks `clips` against the rig's clips and masks.
fn check_clips(
    rig: &AnimationRig,
    args: &CommandArgs,
    clips: &[ClipPlayback],
) -> Result<(), CommandError> {
    for clip in clips {
        if !rig.nodes.contains_key(&clip.clip) {
            return Err(args.failure(format!(
                "this model has no animation clip `{}`; its clips: {}",
                clip.clip,
                rig.clip_names()
            )));
        }
        if rig.setup.layer_of(clip.mask.as_deref()).is_none() {
            return Err(args.failure(format!(
                "this model has no bone mask `{}`; its masks: {}",
                clip.mask.as_deref().unwrap_or_default(),
                rig.mask_names()
            )));
        }
    }
    Ok(())
}

/// Replaces the model's playback with `clips`, validating them against the file's clips, and
/// restarts every clip's time.
fn set_playback(
    world: &mut World,
    args: &CommandArgs,
    entity: Entity,
    clips: Vec<ClipPlayback>,
) -> CommandResult {
    let playback = AnimationPlayback { clips };
    playback
        .validate()
        .map_err(|message| args.failure(message))?;
    let rig = world.get::<AnimationRig>(entity).expect("rig ensured");
    check_clips(rig, args, &playback.clips)?;
    world
        .get_mut::<AnimationRig>(entity)
        .expect("rig ensured")
        .times
        .clear();
    world.entity_mut(entity).insert(playback);
    Ok(CommandOutcome::Continue)
}

/// `animation.list <model>`: logs the clips, their lengths and the masks.
fn list_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let (name, entity) = model_with_rig(world, args)?;
    let rig = world.get::<AnimationRig>(entity).expect("rig ensured");
    for (clip, duration) in &rig.durations {
        info!("model `{name}` clip `{clip}`: {duration:.3} s");
    }
    info!("model `{name}` masks: {}", rig.mask_names());
    Ok(CommandOutcome::Continue)
}

fn parse_looping(args: &CommandArgs, index: usize) -> Result<bool, CommandError> {
    let mode: String = args.parse(index, "once|loop")?;
    match mode.as_str() {
        "once" => Ok(false),
        "loop" => Ok(true),
        other => Err(args.failure(format!(
            "<once|loop> must be `once` or `loop`, got `{other}`"
        ))),
    }
}

/// `animation.play <model> <clip> <once|loop> <speed>`: plays one clip, replacing the rest.
fn play_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let clip: String = args.parse(1, "clip")?;
    let looping = parse_looping(args, 2)?;
    let speed: f32 = args.parse(3, "speed")?;
    let (_, entity) = model_with_rig(world, args)?;
    let playback = ClipPlayback {
        speed,
        looping,
        ..ClipPlayback::once(clip)
    };
    set_playback(world, args, entity, vec![playback])
}

/// `animation.blend <model> <clipA> <clipB> <weightB>`: two looping clips, weights
/// `1 - weightB` and `weightB`.
fn blend_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let first: String = args.parse(1, "clipA")?;
    let second: String = args.parse(2, "clipB")?;
    let weight: f32 = args.parse(3, "weightB")?;
    let (_, entity) = model_with_rig(world, args)?;
    let clips = vec![
        ClipPlayback {
            weight: 1.0 - weight,
            ..ClipPlayback::looping(first)
        },
        ClipPlayback {
            weight,
            ..ClipPlayback::looping(second)
        },
    ];
    set_playback(world, args, entity, clips)
}

/// `animation.layer <model> <clip> <base|mask> <weight> <once|loop> <speed>`: adds the clip to the
/// list (or changes it, keeping its time), leaving the other clips as they are.
fn layer_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(6)?;
    let clip: String = args.parse(1, "clip")?;
    let mask: String = args.parse(2, "base|mask")?;
    let weight: f32 = args.parse(3, "weight")?;
    let looping = parse_looping(args, 4)?;
    let speed: f32 = args.parse(5, "speed")?;
    let (_, entity) = model_with_rig(world, args)?;
    let entry = ClipPlayback {
        clip: clip.clone(),
        weight,
        speed,
        looping,
        mask: (mask != "base").then_some(mask),
        time: None,
    };
    let mut playback = world
        .get::<AnimationPlayback>(entity)
        .cloned()
        .unwrap_or_default();
    match playback.clips.iter_mut().find(|listed| listed.clip == clip) {
        Some(listed) => *listed = entry,
        None => playback.clips.push(entry),
    }
    playback
        .validate()
        .map_err(|message| args.failure(message))?;
    check_clips(
        world.get::<AnimationRig>(entity).expect("rig ensured"),
        args,
        &playback.clips,
    )?;
    world.entity_mut(entity).insert(playback);
    Ok(CommandOutcome::Continue)
}

/// `animation.set_time <model> <clip> <seconds>`: holds a listed clip at that time (a frozen
/// frame) until the list changes it again.
fn set_time_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(3)?;
    let clip: String = args.parse(1, "clip")?;
    let seconds: f32 = args.parse(2, "seconds")?;
    if !(seconds.is_finite() && seconds >= 0.0) {
        return Err(args.failure(format!("seconds must be 0 or more, got {seconds}")));
    }
    let (name, entity) = model_with_rig(world, args)?;
    let mut playback = world
        .get::<AnimationPlayback>(entity)
        .cloned()
        .unwrap_or_default();
    let Some(listed) = playback.clips.iter_mut().find(|listed| listed.clip == clip) else {
        return Err(args.failure(format!("model `{name}` is not playing `{clip}`")));
    };
    listed.time = Some(seconds);
    world.entity_mut(entity).insert(playback);
    Ok(CommandOutcome::Continue)
}

/// The model named by argument 0 and its setup (the default when it has none).
fn model_setup(
    world: &mut World,
    args: &CommandArgs,
) -> Result<(Entity, AnimationSetup), CommandError> {
    let name: String = args.parse(0, "model")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    if world.get::<ModelGltf>(entity).is_none() {
        return Err(args.failure(format!(
            "`{name}` is not a glTF model made by `model.spawn`"
        )));
    }
    let setup = world
        .get::<AnimationSetup>(entity)
        .cloned()
        .unwrap_or_default();
    Ok((entity, setup))
}

/// `animation.use_clips <model> <path>`: the model plays the clips of that glTF file.
fn use_clips_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let path: String = args.parse(1, "path")?;
    let (entity, mut setup) = model_setup(world, args)?;
    setup.clips_from = Some(path);
    world.entity_mut(entity).insert(setup);
    Ok(CommandOutcome::Continue)
}

/// `animation.mask <model> <mask> <joint...>`: adds (or replaces) a bone mask, above the others.
fn mask_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    let joints: Vec<String> = args.rest(2).to_vec();
    if joints.is_empty() {
        return Err(args.failure("name at least one joint after the mask"));
    }
    let mask: String = args.parse(1, "mask")?;
    let (entity, mut setup) = model_setup(world, args)?;
    setup.masks.retain(|listed| listed.name != mask);
    setup.masks.push(BoneMask { name: mask, joints });
    setup.validate().map_err(|message| args.failure(message))?;
    world.entity_mut(entity).insert(setup);
    Ok(CommandOutcome::Continue)
}

/// `animation.stop <model>`: stops every clip; the model keeps its pose.
fn stop_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let (_, entity) = model_with_rig(world, args)?;
    set_playback(world, args, entity, Vec::new())
}

/// `assert.animation_ready <model>`: its rig is built (its files are loaded and match).
fn assert_ready_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    model_with_rig(world, args)?;
    Ok(CommandOutcome::Continue)
}

/// The listed clip `clip` of the model named by argument 0, plus its time.
fn listed_clip(
    world: &mut World,
    args: &CommandArgs,
    clip: &str,
) -> Result<(ClipPlayback, f32, f32), CommandError> {
    let (name, entity) = model_with_rig(world, args)?;
    let playback = world.get::<AnimationPlayback>(entity).expect("ensured");
    let rig = world.get::<AnimationRig>(entity).expect("ensured");
    let Some(found) = playback.clips.iter().find(|c| c.clip == clip) else {
        let listed: Vec<&str> = playback.clips.iter().map(|c| c.clip.as_str()).collect();
        return Err(args.failure(format!(
            "model `{name}` is not playing `{clip}`; playing: {}",
            if listed.is_empty() {
                "(nothing)".to_string()
            } else {
                listed.join(", ")
            }
        )));
    };
    let duration = rig.durations.get(clip).copied().unwrap_or(0.0);
    let time = found
        .time
        .unwrap_or_else(|| rig.times.get(clip).copied().unwrap_or(0.0));
    Ok((found.clone(), time, duration))
}

/// `assert.animation_playing <model> <clip>`.
fn assert_playing_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let clip: String = args.parse(1, "clip")?;
    listed_clip(world, args, &clip)?;
    Ok(CommandOutcome::Continue)
}

/// `assert.animation_time <model> <clip> <seconds>`: the clip's pose time (wrapped for loops).
fn assert_time_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(3)?;
    let clip: String = args.parse(1, "clip")?;
    let expected: f32 = args.parse(2, "seconds")?;
    let (found, time, duration) = listed_clip(world, args, &clip)?;
    let actual = clip_pose_time(time, duration, found.looping);
    if (actual - expected).abs() <= TIME_TOLERANCE {
        Ok(CommandOutcome::Continue)
    } else {
        Err(args.failure(format!(
            "clip `{clip}` is at {actual} s, expected {expected} s (tolerance {TIME_TOLERANCE})"
        )))
    }
}

/// `assert.animation_weight <model> <clip> <weight>`.
fn assert_weight_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(3)?;
    let clip: String = args.parse(1, "clip")?;
    let expected: f32 = args.parse(2, "weight")?;
    let (found, _, _) = listed_clip(world, args, &clip)?;
    if (found.weight - expected).abs() <= TIME_TOLERANCE {
        Ok(CommandOutcome::Continue)
    } else {
        Err(args.failure(format!(
            "clip `{clip}` has weight {}, expected {expected}",
            found.weight
        )))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn looping_clips_wrap_and_one_shots_hold_before_the_end() {
        assert!((clip_pose_time(2.5, 1.0, true) - 0.5).abs() < 1e-6);
        assert_eq!(clip_pose_time(0.25, 1.0, false), 0.25);
        assert!(clip_pose_time(5.0, 1.0, false) < 1.0);
        assert_eq!(clip_pose_time(5.0, 0.0, true), 0.0);
        assert_eq!(clip_pose_time(-1.0, 2.0, false), 0.0);
    }

    #[test]
    fn only_non_looping_clips_finish() {
        let once = ClipPlayback::once("Walk");
        assert!(one_shot_finished(&once, 1.0, 1.0));
        assert!(!one_shot_finished(&once, 0.99, 1.0));
        assert!(!one_shot_finished(
            &ClipPlayback::looping("Walk"),
            10.0,
            1.0
        ));
        let held = ClipPlayback {
            time: Some(5.0),
            ..ClipPlayback::once("Walk")
        };
        assert!(
            !one_shot_finished(&held, 5.0, 1.0),
            "a caller's time never finishes"
        );
    }

    use crate::{CommandScript, RetreatCommandsPlugin};

    /// A model with a hand-made rig: clips `Short` (0.25 s) and `Long` (1 s), no glTF file.
    fn app_with_model(script: &str) -> (App, Entity) {
        let mut app = App::new();
        app.add_plugins((MinimalPlugins, AssetPlugin::default()))
            .init_asset::<AnimationClip>()
            .init_asset::<AnimationGraph>()
            .add_plugins(RetreatCommandsPlugin {
                seed: 0,
                command_script: Some(CommandScript::from_text("test.cmds", script)),
            })
            .add_plugins(AnimationCommandsPlugin);
        let clips = {
            let mut assets = app.world_mut().resource_mut::<Assets<AnimationClip>>();
            [
                assets.add(AnimationClip::default()),
                assets.add(AnimationClip::default()),
            ]
        };
        let (graph, indices) = AnimationGraph::from_clips(clips);
        let graph = app
            .world_mut()
            .resource_mut::<Assets<AnimationGraph>>()
            .add(graph);
        let player = app
            .world_mut()
            .spawn((AnimationPlayer::default(), AnimationGraphHandle(graph)))
            .id();
        let nodes = BTreeMap::from([
            ("Short".to_string(), indices[0]),
            ("Long".to_string(), indices[1]),
        ]);
        let durations = BTreeMap::from([("Short".to_string(), 0.25), ("Long".to_string(), 1.0)]);
        let model = app
            .world_mut()
            .spawn((
                Name::new("fox"),
                AnimationRig::new(player, nodes, durations),
                AnimationPlayback::default(),
            ))
            .id();
        (app, model)
    }

    fn run(script: &str) -> (App, Entity, Option<String>) {
        let (mut app, model) = app_with_model(script);
        for _ in 0..500 {
            app.update();
            if app.should_exit().is_some() {
                break;
            }
        }
        let failure = app
            .world()
            .resource::<CommandScript>()
            .failure()
            .map(String::from);
        (app, model, failure)
    }

    #[test]
    fn a_looping_clip_advances_one_tick_of_time_per_script_line() {
        // 1/64 s per tick. `animation.play` runs on tick 1 and the clip advances later in that
        // tick; the assert on tick 3 runs before tick 3's advance, so it sees two ticks.
        let (_, _, failure) = run("animation.play fox Long loop 1
assert.animation_playing fox Long
             assert.animation_time fox Long 0.03125
quit
");
        assert_eq!(failure, None);
    }

    #[test]
    fn speed_scales_time_and_loops_wrap() {
        let (_, _, failure) = run("animation.play fox Long loop 2
wait 64
assert.animation_time fox Long 0.0625
quit
");
        // 66 ticks at 2x = 2.0625 s -> wraps to 0.0625 s on a 1 s clip.
        assert_eq!(failure, None);
    }

    #[test]
    fn a_one_shot_leaves_the_list_when_it_ends() {
        let (_, _, failure) = run("animation.play fox Short once 1
wait 8
assert.animation_playing fox Short
wait 16
assert.animation_playing fox Short
quit
");
        let failure = failure.expect("the 0.25 s clip must be over after 24 ticks");
        assert!(
            failure.contains("is not playing `Short`; playing: (nothing)"),
            "{failure}"
        );
    }

    #[test]
    fn a_blend_lists_both_clips_with_their_weights() {
        let (_, _, failure) = run("animation.blend fox Short Long 0.25
assert.animation_weight fox Short 0.75
             assert.animation_weight fox Long 0.25
animation.stop fox
quit
");
        assert_eq!(failure, None);
    }

    #[test]
    fn bevys_player_gets_the_pose_time_with_speed_zero() {
        let (mut app, model, failure) = run("animation.play fox Long loop 1
wait 15
quit
");
        assert_eq!(failure, None);
        app.update();
        let rig_player = app.world().get::<AnimationRig>(model).unwrap().player;
        let node = app.world().get::<AnimationRig>(model).unwrap().nodes["Long"][0];
        let player = app.world().get::<AnimationPlayer>(rig_player).unwrap();
        let active = player.animation(node).expect("the clip is active");
        assert_eq!(
            active.speed(),
            0.0,
            "Bevy must never advance the clip itself"
        );
        assert!(
            active.seek_time() > 0.2 && active.seek_time() < 1.0,
            "{}",
            active.seek_time()
        );
    }

    #[test]
    fn errors_name_the_clips_and_the_choices() {
        let (_, _, failure) = run("animation.play fox Fly loop 1
quit
");
        let failure = failure.expect("unknown clip must fail");
        assert!(
            failure.contains("no animation clip `Fly`; its clips: Long, Short"),
            "{failure}"
        );
        let (_, _, failure) = run("animation.play fox Long twice 1
quit
");
        assert!(
            failure
                .expect("bad mode")
                .contains("must be `once` or `loop`")
        );
        let (_, _, failure) = run("animation.play fox Long loop 9
quit
");
        assert!(
            failure
                .expect("bad speed")
                .contains("speed of clip `Long` must be from 0 to 4")
        );
        let (_, _, failure) = run("animation.blend fox Short Long 2
quit
");
        assert!(failure.expect("bad weight").contains("weight of clip"));
        let (_, _, failure) = run("animation.play nobody Long loop 1
quit
");
        assert!(
            failure
                .expect("no model")
                .contains("no entity is named `nobody`")
        );
    }

    #[test]
    fn an_entity_that_is_not_a_model_cannot_animate() {
        let (mut app, _) = app_with_model(
            "animation.play plain Long loop 1
quit
",
        );
        app.world_mut().spawn(Name::new("plain"));
        for _ in 0..10 {
            app.update();
        }
        let failure = app
            .world()
            .resource::<CommandScript>()
            .failure()
            .map(String::from);
        let failure = failure.expect("a plain entity must be rejected");
        assert!(failure.contains("not a glTF model"), "{failure}");
    }

    /// Two joints `a` and `b` under a player, a base clip turning both about X and a clip turning
    /// about Y, layered on the mask `only_b` (joint `b`) at `layer_weight`. Bevy's own animation
    /// system poses them.
    fn layered_joints(layer_weight: f32) -> (Quat, Quat) {
        use bevy::animation::{animated_field, animation_curves::AnimatableCurve};
        use bevy::curve::{ConstantCurve, Interval};
        let mut app = App::new();
        app.add_plugins((
            MinimalPlugins,
            AssetPlugin::default(),
            bevy::animation::AnimationPlugin,
        ));
        let turn = |rotation: Quat| {
            let mut clip = AnimationClip::default();
            for joint in ["a", "b"] {
                let target =
                    AnimationTargetId::from_names([Name::new("root"), Name::new(joint)].iter());
                clip.add_curve_to_target(
                    target,
                    AnimatableCurve::new(
                        animated_field!(Transform::rotation),
                        ConstantCurve::new(Interval::new(0.0, 1.0).unwrap(), rotation),
                    ),
                );
            }
            clip
        };
        let (base, over) = {
            let mut clips = app.world_mut().resource_mut::<Assets<AnimationClip>>();
            (
                clips.add(turn(Quat::from_rotation_x(1.0))),
                clips.add(turn(Quat::from_rotation_y(1.0))),
            )
        };
        let root = app
            .world_mut()
            .spawn((Name::new("model/root"), Transform::default()))
            .id();
        let mut joints = Vec::new();
        let mut entities = Vec::new();
        for joint in ["a", "b"] {
            let target =
                AnimationTargetId::from_names([Name::new("root"), Name::new(joint)].iter());
            let entity = app
                .world_mut()
                .spawn((
                    Name::new(format!("model/{joint}")),
                    Transform::default(),
                    target,
                    AnimatedBy(root),
                    ChildOf(root),
                ))
                .id();
            joints.push((target, joint.to_string()));
            entities.push(entity);
        }
        let masks = vec![BoneMask {
            name: "only_b".to_string(),
            joints: vec!["b".to_string()],
        }];
        let clips = vec![("base".to_string(), base), ("over".to_string(), over)];
        let (graph, nodes) = build_layered_graph(&clips, &joints, &masks).unwrap();
        let graph = app
            .world_mut()
            .resource_mut::<Assets<AnimationGraph>>()
            .add(graph);
        let setup = AnimationSetup {
            clips_from: None,
            masks,
        };
        let playback = vec![
            ClipPlayback::looping("base"),
            ClipPlayback {
                weight: layer_weight,
                mask: Some("only_b".to_string()),
                ..ClipPlayback::looping("over")
            },
        ];
        let mut player = AnimationPlayer::default();
        for ((name, layer_nodes), _) in nodes.iter().zip(0..) {
            let (layer, weight) = if name == "base" {
                (0, 1.0)
            } else {
                node_weights(&playback, &setup)[1]
            };
            player.play(layer_nodes[layer]).set_weight(weight);
        }
        app.world_mut()
            .entity_mut(root)
            .insert((player, AnimationGraphHandle(graph)));
        for _ in 0..3 {
            app.update();
        }
        let rotation = |entity: Entity| app.world().get::<Transform>(entity).unwrap().rotation;
        (rotation(entities[0]), rotation(entities[1]))
    }

    #[test]
    fn a_masked_layer_moves_only_its_joints_by_its_weight() {
        let (a, b) = layered_joints(1.0);
        assert!(a.angle_between(Quat::from_rotation_x(1.0)) < 1e-3, "{a:?}");
        assert!(b.angle_between(Quat::from_rotation_y(1.0)) < 1e-3, "{b:?}");
        let (a, b) = layered_joints(0.5);
        assert!(a.angle_between(Quat::from_rotation_x(1.0)) < 1e-3, "{a:?}");
        let halfway = Quat::from_rotation_x(1.0).slerp(Quat::from_rotation_y(1.0), 0.5);
        assert!(b.angle_between(halfway) < 2e-2, "{b:?} vs {halfway:?}");
        let (_, b) = layered_joints(0.0);
        assert!(b.angle_between(Quat::from_rotation_x(1.0)) < 1e-3, "{b:?}");
    }

    #[test]
    fn mask_groups_hold_the_joints_outside_each_mask() {
        let id = |name: &str| {
            let names = [Name::new(name.to_string())];
            AnimationTargetId::from_names(names.iter())
        };
        let joints = vec![
            (id("hip"), "hip".to_string()),
            (id("arm"), "arm".to_string()),
        ];
        let masks = vec![
            BoneMask {
                name: "arms".to_string(),
                joints: vec!["arm".to_string()],
            },
            BoneMask {
                name: "all".to_string(),
                joints: vec!["arm".to_string(), "hip".to_string()],
            },
        ];
        let groups = mask_groups_of(&joints, &masks).unwrap();
        assert_eq!(groups[0], (id("hip"), vec![0]));
        assert_eq!(groups[1], (id("arm"), vec![]));
        let missing = vec![BoneMask {
            name: "tail".to_string(),
            joints: vec!["tail_01".to_string()],
        }];
        let error = mask_groups_of(&joints, &missing).unwrap_err();
        assert!(
            error.contains("`tail` names joints the model does not have: tail_01"),
            "{error}"
        );
    }

    #[test]
    fn binding_gives_every_node_the_target_of_its_path_of_gltf_names() {
        let mut world = World::new();
        let model = world.spawn(Name::new("hero/visual")).id();
        let scene = world.spawn(ChildOf(model)).id();
        let base = world
            .spawn((Name::new("hero/visual/character_base"), ChildOf(scene)))
            .id();
        let rig = world
            .spawn((Name::new("hero/visual/character_rig"), ChildOf(base)))
            .id();
        let player =
            bind_animation_targets(&mut world, model, "hero/visual", "character_base").unwrap();
        assert_eq!(player, base);
        assert!(world.get::<AnimationPlayer>(base).is_some());
        let expected = AnimationTargetId::from_names(
            [Name::new("character_base"), Name::new("character_rig")].iter(),
        );
        assert_eq!(world.get::<AnimationTargetId>(rig), Some(&expected));
        let error =
            bind_animation_targets(&mut world, model, "hero/visual", "armature").unwrap_err();
        assert!(
            error.contains("root node `armature` is not in the model"),
            "{error}"
        );
    }

    #[test]
    fn node_weights_put_each_clip_in_its_layer() {
        let setup = AnimationSetup {
            clips_from: None,
            masks: vec![BoneMask {
                name: "upper".to_string(),
                joints: vec!["spine".to_string()],
            }],
        };
        let clips = vec![
            ClipPlayback {
                weight: 0.25,
                ..ClipPlayback::looping("walk")
            },
            ClipPlayback {
                weight: 0.75,
                ..ClipPlayback::looping("run")
            },
            ClipPlayback {
                weight: 0.5,
                mask: Some("upper".to_string()),
                ..ClipPlayback::once("slash")
            },
        ];
        let weights = node_weights(&clips, &setup);
        assert_eq!(weights[0], (0, 0.25));
        assert_eq!(weights[1], (0, 0.75));
        assert_eq!(weights[2].0, 1);
        assert!(
            (weights[2].1 - 1.0).abs() < 1e-4,
            "0.5 of the pose: equal weight with below"
        );
    }
}
