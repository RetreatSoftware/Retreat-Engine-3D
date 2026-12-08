//! Draws what a character wears: the contract's `CharacterOutfit` on top of its `CharacterVisual`
//! (equipment shown on the character, 2026-12-08). Render only.
//!
//! - Every attachment is a model child `<name>/outfit/<index>` of the visual child, hidden until
//!   it is bound. Binding waits for the character's model (and its animation rig when the clips
//!   come from another file: the rig gives the joints their animation targets, which must not
//!   reach the attachments) and for the attachment's own file.
//! - A rigid attachment (`AttachmentMount::Joint`) is re-parented onto the model's node of that
//!   glTF name with no offset: the attachment is modelled in the joint's frame.
//! - A skinned attachment (`AttachmentMount::Skinned`) stays a child of the visual (so it is placed,
//!   culled and hidden like the body) and every `SkinnedMesh` in it has its joints replaced by the
//!   character's joints of the same glTF names. Its own copy of the skeleton stays in its rest pose
//!   and is not drawn. The inverse bind matrices stay the attachment's: it must be made on the same
//!   skeleton in the same rest pose.
//! - `hidden_parts` hides the model's nodes of those glTF names (`Visibility::Hidden`) and shows a
//!   part again when it leaves the list.
//! - A changed attachment list or a rebuilt model rebuilds every attachment. A model, joint or part
//!   that does not exist fails the running script once, with the names that do exist.
//!
//! Commands: `visual.attach <name> <model> <joint|skinned>`, `visual.hide_part <name> <part>`,
//! `visual.clear_outfit <name>`, `assert.outfit_ready <name> <pieces>`,
//! `assert.part_hidden <name> <part> <true|false>`.

use std::collections::BTreeMap;

use bevy::mesh::skinning::SkinnedMesh;
use bevy::prelude::*;
use retreat_engine_api::{
    AnimationSetup, AttachmentMount, CharacterOutfit, CommandArgs, CommandOutcome, CommandResult,
    VisualAttachment,
};

use crate::animation::AnimationRig;
use crate::command_script::fail_running_script;
use crate::entity_names::find_unique_entity_by_name;
use crate::model::{MODEL_NODE_NAME_SEPARATOR, is_model_loading, spawn_model};
use crate::pending_command_work::PendingCommandWork;
use crate::platform::HAS_FILE_SYSTEM;
use crate::visuals::visual_child_of;

/// The middle part of an attachment's name: `<name>/outfit/<number>` (numbers are never reused
/// on one owner, so a kept piece and a new one never share a name).
pub const OUTFIT_NAME_PART: &str = "outfit";

/// On an attachment's model entity: how it is mounted and whether that is done.
#[derive(Component, Debug, Clone)]
pub(crate) struct OutfitPiece {
    mount: AttachmentMount,
    bound: bool,
}

/// On the owner: what its outfit was built from and on which visual child.
#[derive(Component, Debug)]
struct BuiltOutfit {
    visual: Entity,
    attachments: Vec<VisualAttachment>,
    pieces: Vec<Entity>,
    /// The hidden-part names applied, and the entities hidden for them.
    hidden_names: Vec<String>,
    hidden: Vec<Entity>,
    /// A failure was reported for this build (reported once).
    failed: bool,
    /// The number the next piece's name takes.
    next_number: u64,
}

/// Builds, binds and hides; runs after the visuals are built (`visuals.rs`).
pub(crate) fn build_character_outfits(world: &mut World) {
    let mut owners_query = world.query::<(Entity, &Name, Option<&CharacterOutfit>)>();
    let owners: Vec<(Entity, String, CharacterOutfit)> = owners_query
        .iter(world)
        .filter_map(|(entity, name, outfit)| {
            outfit.map(|outfit| (entity, name.as_str().to_string(), outfit.clone()))
        })
        .collect();
    for (owner, name, outfit) in owners {
        let Some(visual) = visual_child_of(world, owner) else {
            continue;
        };
        rebuild_pieces_if_changed(world, owner, &name, visual, &outfit);
        if let Err(problem) = bind_and_hide(world, owner, visual, &outfit) {
            report_once(world, owner, &name, &problem);
        }
    }
    drop_outfits_taken_off(world);
}

/// An outfit taken off its owner (or a visual taken off) shows the hidden parts again and drops
/// the pieces.
fn drop_outfits_taken_off(world: &mut World) {
    let mut query = world.query_filtered::<Entity, (With<BuiltOutfit>, Without<CharacterOutfit>)>();
    let dropped: Vec<Entity> = query.iter(world).collect();
    for owner in dropped {
        if let Some(built) = world.entity_mut(owner).take::<BuiltOutfit>() {
            despawn_pieces(world, &built.pieces);
            show_again(world, &built.hidden);
        }
    }
}

/// Despawns pieces; a piece still loading gives back the script's wait it started (a script
/// equipping items on consecutive lines replaces a piece before it has loaded).
fn despawn_pieces(world: &mut World, pieces: &[Entity]) {
    for piece in pieces {
        if world.get_entity(*piece).is_err() {
            continue;
        }
        if is_model_loading(world, *piece) {
            world.resource_mut::<PendingCommandWork>().finish();
        }
        world.despawn(*piece);
    }
}

/// For each wanted attachment, the index of an equal old one it keeps (each old one kept at most
/// once), so changing one item does not reload the others.
pub(crate) fn kept_pieces(
    old: &[VisualAttachment],
    new: &[VisualAttachment],
) -> Vec<Option<usize>> {
    let mut used = vec![false; old.len()];
    new.iter()
        .map(|wanted| {
            let found = (0..old.len()).find(|index| !used[*index] && &old[*index] == wanted);
            if let Some(index) = found {
                used[index] = true;
            }
            found
        })
        .collect()
}

fn show_again(world: &mut World, hidden: &[Entity]) {
    for part in hidden {
        if let Ok(mut entity) = world.get_entity_mut(*part) {
            entity.insert(Visibility::Inherited);
        }
    }
}

/// Spawns the pieces again when the attachment list changed or the model was rebuilt.
fn rebuild_pieces_if_changed(
    world: &mut World,
    owner: Entity,
    name: &str,
    visual: Entity,
    outfit: &CharacterOutfit,
) {
    let unchanged = world
        .get::<BuiltOutfit>(owner)
        .is_some_and(|built| built.visual == visual && built.attachments == outfit.attachments);
    if unchanged {
        return;
    }
    let (old_attachments, old_pieces, old_hidden, old_names, mut number) =
        match world.entity_mut(owner).take::<BuiltOutfit>() {
            Some(built) if built.visual == visual => (
                built.attachments,
                built.pieces,
                built.hidden,
                built.hidden_names,
                built.next_number,
            ),
            // A rebuilt model has new parts: no piece and nothing hidden of the old one is kept.
            Some(built) => {
                despawn_pieces(world, &built.pieces);
                (
                    Vec::new(),
                    Vec::new(),
                    Vec::new(),
                    Vec::new(),
                    built.next_number,
                )
            }
            None => (Vec::new(), Vec::new(), Vec::new(), Vec::new(), 0),
        };
    let kept = kept_pieces(&old_attachments, &outfit.attachments);
    let dropped: Vec<Entity> = old_pieces
        .iter()
        .enumerate()
        .filter(|(index, _)| !kept.contains(&Some(*index)))
        .map(|(_, piece)| *piece)
        .collect();
    despawn_pieces(world, &dropped);
    let mut pieces = Vec::new();
    for (attachment, keep) in outfit.attachments.iter().zip(&kept) {
        if let Some(index) = keep {
            pieces.push(old_pieces[*index]);
            continue;
        }
        let piece_name = format!("{name}/{OUTFIT_NAME_PART}/{number}");
        number += 1;
        match spawn_model(
            world,
            &piece_name,
            &attachment.model,
            Transform::IDENTITY,
            HAS_FILE_SYSTEM,
        ) {
            Ok(piece) => {
                world.entity_mut(piece).insert((
                    ChildOf(visual),
                    Visibility::Hidden,
                    OutfitPiece {
                        mount: attachment.mount.clone(),
                        bound: false,
                    },
                ));
                pieces.push(piece);
            }
            Err(message) => {
                let message = format!("the outfit of `{name}`: {message}");
                error!("{message}");
                fail_running_script(world, message);
            }
        }
    }
    world.entity_mut(owner).insert(BuiltOutfit {
        visual,
        attachments: outfit.attachments.clone(),
        pieces,
        hidden_names: old_names,
        hidden: old_hidden,
        failed: false,
        next_number: number,
    });
}

fn report_once(world: &mut World, owner: Entity, name: &str, problem: &str) {
    let Some(mut built) = world.get_mut::<BuiltOutfit>(owner) else {
        return;
    };
    if built.failed {
        return;
    }
    built.failed = true;
    let message = format!("the outfit of `{name}`: {problem}");
    error!("{message}");
    fail_running_script(world, message);
}

/// Whether the character's model is ready for its outfit: loaded, and its rig built when its clips
/// come from another file.
fn model_ready(world: &World, visual: Entity) -> bool {
    if is_model_loading(world, visual) {
        return false;
    }
    let clips_elsewhere = world
        .get::<AnimationSetup>(visual)
        .is_some_and(|setup| setup.clips_from.is_some());
    !clips_elsewhere || world.get::<AnimationRig>(visual).is_some()
}

fn bind_and_hide(
    world: &mut World,
    owner: Entity,
    visual: Entity,
    outfit: &CharacterOutfit,
) -> Result<(), String> {
    if !model_ready(world, visual) {
        return Ok(());
    }
    let Some(built) = world.get::<BuiltOutfit>(owner) else {
        return Ok(());
    };
    if built.failed {
        return Ok(());
    }
    let pieces = built.pieces.clone();
    let hidden_names = built.hidden_names.clone();
    let model_nodes = model_nodes(world, visual);
    if hidden_names != outfit.hidden_parts {
        apply_hidden_parts(world, owner, &model_nodes, &outfit.hidden_parts)?;
    }
    for piece in pieces {
        bind_piece(world, piece, &model_nodes)?;
    }
    Ok(())
}

/// The character model's own nodes by glTF name (the attachments below it left out).
pub(crate) fn model_nodes(world: &World, visual: Entity) -> BTreeMap<String, Entity> {
    let prefix = world
        .get::<Name>(visual)
        .map_or(String::new(), |name| name.as_str().to_string());
    let mut nodes = BTreeMap::new();
    let mut stack = vec![visual];
    while let Some(entity) = stack.pop() {
        if entity != visual && world.get::<OutfitPiece>(entity).is_some() {
            continue;
        }
        if entity != visual
            && let Some(name) = world.get::<Name>(entity)
        {
            nodes.insert(gltf_name(&prefix, name.as_str()).to_string(), entity);
        }
        if let Some(children) = world.get::<Children>(entity) {
            stack.extend(children.iter());
        }
    }
    nodes
}

/// A node's glTF name: the engine names it `<model>/<glTF name>`.
fn gltf_name<'a>(model_name: &str, name: &'a str) -> &'a str {
    name.strip_prefix(model_name)
        .and_then(|rest| rest.strip_prefix(MODEL_NODE_NAME_SEPARATOR))
        .unwrap_or(name)
}

fn apply_hidden_parts(
    world: &mut World,
    owner: Entity,
    model_nodes: &BTreeMap<String, Entity>,
    parts: &[String],
) -> Result<(), String> {
    let mut wanted = Vec::new();
    for part in parts {
        let Some(entity) = model_nodes.get(part) else {
            return Err(format!(
                "the model has no part `{part}` to hide (its nodes: {})",
                node_list(model_nodes)
            ));
        };
        wanted.push(*entity);
    }
    let old = world
        .get::<BuiltOutfit>(owner)
        .map(|built| built.hidden.clone())
        .unwrap_or_default();
    let shown: Vec<Entity> = old.into_iter().filter(|e| !wanted.contains(e)).collect();
    show_again(world, &shown);
    for entity in &wanted {
        world.entity_mut(*entity).insert(Visibility::Hidden);
    }
    if let Some(mut built) = world.get_mut::<BuiltOutfit>(owner) {
        built.hidden = wanted;
        built.hidden_names = parts.to_vec();
    }
    Ok(())
}

fn node_list(nodes: &BTreeMap<String, Entity>) -> String {
    nodes.keys().cloned().collect::<Vec<_>>().join(", ")
}

/// Mounts one loaded piece (once).
fn bind_piece(
    world: &mut World,
    piece: Entity,
    model_nodes: &BTreeMap<String, Entity>,
) -> Result<(), String> {
    let Some(state) = world.get::<OutfitPiece>(piece).cloned() else {
        return Ok(());
    };
    if state.bound || is_model_loading(world, piece) {
        return Ok(());
    }
    let model = world
        .get::<Name>(piece)
        .map_or(String::new(), |name| name.as_str().to_string());
    match &state.mount {
        AttachmentMount::Joint(joint) => {
            let Some(node) = model_nodes.get(joint) else {
                return Err(format!(
                    "`{model}` is mounted on joint `{joint}`, which the model lacks (its nodes: {})",
                    node_list(model_nodes)
                ));
            };
            world
                .entity_mut(piece)
                .insert((ChildOf(*node), Transform::IDENTITY));
        }
        AttachmentMount::Skinned => {
            rebind_skins(world, piece, &model, model_nodes)?;
        }
    }
    world.entity_mut(piece).insert((
        Visibility::Inherited,
        OutfitPiece {
            bound: true,
            ..state
        },
    ));
    Ok(())
}

/// Every `SkinnedMesh` at or below `piece` gets the model's joints of the same glTF names.
fn rebind_skins(
    world: &mut World,
    piece: Entity,
    piece_name: &str,
    model_nodes: &BTreeMap<String, Entity>,
) -> Result<(), String> {
    let mut skinned = Vec::new();
    let mut stack = vec![piece];
    while let Some(entity) = stack.pop() {
        if world.get::<SkinnedMesh>(entity).is_some() {
            skinned.push(entity);
        }
        if let Some(children) = world.get::<Children>(entity) {
            stack.extend(children.iter());
        }
    }
    if skinned.is_empty() {
        return Err(format!(
            "`{piece_name}` is mounted as skinned but has no skinned mesh"
        ));
    }
    for mesh in skinned {
        let joints = world
            .get::<SkinnedMesh>(mesh)
            .map(|skin| skin.joints.clone());
        let names: Vec<String> = joints
            .unwrap_or_default()
            .iter()
            .map(|joint| {
                world.get::<Name>(*joint).map_or(String::new(), |name| {
                    gltf_name(piece_name, name.as_str()).to_string()
                })
            })
            .collect();
        let retargeted = retarget_joints(&names, model_nodes)?;
        if let Some(mut skin) = world.get_mut::<SkinnedMesh>(mesh) {
            skin.joints = retargeted;
        }
    }
    Ok(())
}

/// The model's joint for each of a skin's joint names, in the skin's order.
pub(crate) fn retarget_joints(
    names: &[String],
    model_nodes: &BTreeMap<String, Entity>,
) -> Result<Vec<Entity>, String> {
    names
        .iter()
        .map(|joint| {
            model_nodes.get(joint).copied().ok_or_else(|| {
                format!(
                    "its skin uses joint `{joint}`, which the character model lacks (made on \
                     another skeleton?)"
                )
            })
        })
        .collect()
}

fn outfit_of(world: &mut World, entity: Entity) -> CharacterOutfit {
    world
        .get::<CharacterOutfit>(entity)
        .cloned()
        .unwrap_or_default()
}

/// `visual.attach <name> <model> <joint|skinned>`.
pub(crate) fn attach_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(3)?;
    let name: String = args.parse(0, "name")?;
    let model: String = args.parse(1, "model")?;
    let mount: String = args.parse(2, "joint")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let mut outfit = outfit_of(world, entity);
    outfit.attachments.push(VisualAttachment {
        model,
        mount: if mount == "skinned" {
            AttachmentMount::Skinned
        } else {
            AttachmentMount::Joint(mount)
        },
    });
    world.entity_mut(entity).insert(outfit);
    Ok(CommandOutcome::Continue)
}

/// `visual.hide_part <name> <part>`.
pub(crate) fn hide_part_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let name: String = args.parse(0, "name")?;
    let part: String = args.parse(1, "part")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let mut outfit = outfit_of(world, entity);
    if !outfit.hidden_parts.contains(&part) {
        outfit.hidden_parts.push(part);
    }
    world.entity_mut(entity).insert(outfit);
    Ok(CommandOutcome::Continue)
}

/// `visual.clear_outfit <name>`.
pub(crate) fn clear_outfit_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "name")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).remove::<CharacterOutfit>();
    Ok(CommandOutcome::Continue)
}

/// `assert.outfit_ready <name> <pieces>`: the outfit has that many pieces, all bound, and its
/// hidden parts applied.
pub(crate) fn assert_outfit_ready_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let name: String = args.parse(0, "name")?;
    let count: usize = args.parse(1, "pieces")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let wanted = outfit_of(world, entity);
    let Some(built) = world.get::<BuiltOutfit>(entity) else {
        // Nothing asked for and nothing built: a character wearing nothing has zero pieces.
        if count == 0 && wanted == CharacterOutfit::default() {
            return Ok(CommandOutcome::Continue);
        }
        return Err(args.failure(format!("`{name}` has no outfit built")));
    };
    let bound = built
        .pieces
        .iter()
        .filter(|piece| world.get::<OutfitPiece>(**piece).is_some_and(|p| p.bound))
        .count();
    if built.pieces.len() != count || bound != count || built.hidden_names != wanted.hidden_parts {
        return Err(args.failure(format!(
            "the outfit of `{name}` has {} pieces, {bound} bound, hidden parts {:?} of {:?}; \
             expected {count} bound",
            built.pieces.len(),
            built.hidden_names,
            wanted.hidden_parts
        )));
    }
    Ok(CommandOutcome::Continue)
}

/// `assert.part_hidden <name> <part> <true|false>`.
pub(crate) fn assert_part_hidden_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(3)?;
    let name: String = args.parse(0, "name")?;
    let part: String = args.parse(1, "part")?;
    let expected: bool = args.parse(2, "hidden")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let Some(visual) = visual_child_of(world, entity) else {
        return Err(args.failure(format!("`{name}` has no visual built")));
    };
    let nodes = model_nodes(world, visual);
    let Some(node) = nodes.get(&part) else {
        return Err(args.failure(format!(
            "the model of `{name}` has no part `{part}` (its nodes: {})",
            node_list(&nodes)
        )));
    };
    let hidden = world.get::<Visibility>(*node) == Some(&Visibility::Hidden);
    if hidden != expected {
        return Err(args.failure(format!(
            "part `{part}` of `{name}` is {}",
            if hidden { "hidden" } else { "shown" }
        )));
    }
    Ok(CommandOutcome::Continue)
}

#[cfg(test)]
mod tests {
    use super::*;
    use bevy::asset::Handle;

    fn node(world: &mut World, name: &str, parent: Option<Entity>) -> Entity {
        let entity = world
            .spawn((Name::new(name.to_string()), Transform::default()))
            .id();
        if let Some(parent) = parent {
            world.entity_mut(entity).insert(ChildOf(parent));
        }
        entity
    }

    /// A loaded character model `hero/visual` with a root, a hand socket and a torso mesh node.
    fn character(world: &mut World) -> (Entity, Entity, Entity, Entity) {
        let visual = node(world, "hero/visual", None);
        let root = node(world, "hero/visual/root", Some(visual));
        let socket = node(world, "hero/visual/socket_hand_r", Some(root));
        let torso = node(world, "hero/visual/body_torso", Some(visual));
        (visual, root, socket, torso)
    }

    #[test]
    fn skin_joints_are_retargeted_by_name_in_the_skins_order() {
        let mut world = World::new();
        let (visual, root, socket, _) = character(&mut world);
        let nodes = model_nodes(&world, visual);
        let names = vec!["socket_hand_r".to_string(), "root".to_string()];
        assert_eq!(retarget_joints(&names, &nodes), Ok(vec![socket, root]));
        let error = retarget_joints(&["tail".to_string()], &nodes).unwrap_err();
        assert!(error.contains("`tail`"), "{error}");
    }

    #[test]
    fn a_rigid_piece_goes_onto_its_joint_and_a_skinned_one_onto_the_models_joints() {
        let mut world = World::new();
        let (visual, root, socket, _) = character(&mut world);
        // A sword piece and an armor piece with its own skeleton copy, both loaded.
        let sword = node(&mut world, "hero/outfit/0", Some(visual));
        world.entity_mut(sword).insert(OutfitPiece {
            mount: AttachmentMount::Joint("socket_hand_r".to_string()),
            bound: false,
        });
        let armor = node(&mut world, "hero/outfit/1", Some(visual));
        world.entity_mut(armor).insert(OutfitPiece {
            mount: AttachmentMount::Skinned,
            bound: false,
        });
        let own_root = node(&mut world, "hero/outfit/1/root", Some(armor));
        let own_socket = node(&mut world, "hero/outfit/1/socket_hand_r", Some(own_root));
        let mesh = node(&mut world, "hero/outfit/1/item_chain_shirt", Some(armor));
        world.entity_mut(mesh).insert(SkinnedMesh {
            inverse_bindposes: Handle::default(),
            joints: vec![own_root, own_socket],
        });
        // The pieces' own nodes are not the model's.
        let nodes = model_nodes(&world, visual);
        assert!(!nodes.values().any(|entity| *entity == own_root));
        bind_piece(&mut world, sword, &nodes).unwrap();
        bind_piece(&mut world, armor, &nodes).unwrap();
        assert_eq!(
            world.get::<ChildOf>(sword).map(ChildOf::parent),
            Some(socket)
        );
        assert_eq!(
            world.get::<SkinnedMesh>(mesh).unwrap().joints,
            vec![root, socket]
        );
        assert!(world.get::<OutfitPiece>(armor).unwrap().bound);
        assert_eq!(world.get::<Visibility>(sword), Some(&Visibility::Inherited));
    }

    #[test]
    fn a_missing_joint_names_the_joints_that_exist() {
        let mut world = World::new();
        let (visual, ..) = character(&mut world);
        let piece = node(&mut world, "hero/outfit/0", Some(visual));
        world.entity_mut(piece).insert(OutfitPiece {
            mount: AttachmentMount::Joint("socket_tail".to_string()),
            bound: false,
        });
        let nodes = model_nodes(&world, visual);
        let error = bind_piece(&mut world, piece, &nodes).unwrap_err();
        assert!(
            error.contains("socket_tail") && error.contains("socket_hand_r"),
            "{error}"
        );
    }

    #[test]
    fn an_unchanged_attachment_keeps_its_piece() {
        let item = |model: &str| VisualAttachment {
            model: model.to_string(),
            mount: AttachmentMount::Skinned,
        };
        let old = vec![item("shirt"), item("sword"), item("sword")];
        let new = vec![
            item("sword"),
            item("boots"),
            item("shirt"),
            item("sword"),
            item("sword"),
        ];
        assert_eq!(
            kept_pieces(&old, &new),
            vec![Some(1), None, Some(0), Some(2), None]
        );
    }

    #[test]
    fn hidden_parts_hide_and_show_again() {
        let mut world = World::new();
        let (visual, _, _, torso) = character(&mut world);
        let owner = world
            .spawn(BuiltOutfit {
                visual,
                attachments: Vec::new(),
                pieces: Vec::new(),
                hidden_names: Vec::new(),
                hidden: Vec::new(),
                failed: false,
                next_number: 0,
            })
            .id();
        let nodes = model_nodes(&world, visual);
        apply_hidden_parts(&mut world, owner, &nodes, &["body_torso".to_string()]).unwrap();
        assert_eq!(world.get::<Visibility>(torso), Some(&Visibility::Hidden));
        apply_hidden_parts(&mut world, owner, &nodes, &[]).unwrap();
        assert_eq!(world.get::<Visibility>(torso), Some(&Visibility::Inherited));
        let error =
            apply_hidden_parts(&mut world, owner, &nodes, &["body_wings".to_string()]).unwrap_err();
        assert!(
            error.contains("body_wings") && error.contains("body_torso"),
            "{error}"
        );
    }
}
