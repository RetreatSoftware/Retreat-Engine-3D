//! Draws the contract's `HitFlash`: every `StandardMaterial` part at or below the entity gets a
//! flat (unlit) red material, then a flat white one, then its own material back. Render only.
//!
//! Time is frame time (`Time`), so under a script a flash lasts the same ticks on every run and
//! stands still while a snapshot is taken. Parts with a custom shader material are not flashed.

use std::time::Duration;

use bevy::prelude::*;
use retreat_engine_api::{CommandArgs, CommandOutcome, CommandResult, HitFlash, HitFlashPhase};

use crate::entity_names::find_unique_entity_by_name;

/// On a flashing owner: how long ago it was hit.
#[derive(Component)]
pub(crate) struct HitFlashClock(Duration);

/// On a mesh part while it flashes: what to give back.
#[derive(Component)]
pub(crate) struct FlashedPart {
    owner: Entity,
    original: Handle<StandardMaterial>,
}

/// Brighter than 1 because tonemapping draws 1.0 as light grey.
const FLASH_WHITE: Color = Color::linear_rgb(8.0, 8.0, 8.0);

/// The two flat materials, made once and shared by every flash.
#[derive(Clone)]
pub(crate) struct FlashMaterials {
    red: Handle<StandardMaterial>,
    white: Handle<StandardMaterial>,
}

fn flat(color: Color) -> StandardMaterial {
    StandardMaterial {
        base_color: color,
        unlit: true,
        ..default()
    }
}

// A system: its queries are its inputs.
#[allow(clippy::too_many_arguments, clippy::type_complexity)]
pub(crate) fn apply_hit_flashes(
    mut flashing: Query<(Entity, Ref<HitFlash>, Option<&mut HitFlashClock>)>,
    children: Query<&Children>,
    mut parts: Query<(&mut MeshMaterial3d<StandardMaterial>, Option<&FlashedPart>)>,
    flashed: Query<(Entity, &FlashedPart)>,
    mut materials: ResMut<Assets<StandardMaterial>>,
    mut made: Local<Option<FlashMaterials>>,
    time: Res<Time>,
    mut commands: Commands,
) {
    let mut still_flashing = Vec::new();
    for (owner, hit, clock) in &mut flashing {
        let seconds = match clock {
            Some(mut clock) => {
                clock.0 = if hit.is_changed() {
                    Duration::ZERO
                } else {
                    clock.0 + time.delta()
                };
                clock.0
            }
            None => {
                commands.entity(owner).insert(HitFlashClock(Duration::ZERO));
                Duration::ZERO
            }
        };
        let Some(phase) = HitFlashPhase::at(seconds.as_secs_f32()) else {
            commands.entity(owner).remove::<(HitFlash, HitFlashClock)>();
            continue;
        };
        still_flashing.push(owner);
        let made = made.get_or_insert_with(|| FlashMaterials {
            red: materials.add(flat(Color::srgb(1.0, 0.0, 0.0))),
            white: materials.add(flat(FLASH_WHITE)),
        });
        let wanted = match phase {
            HitFlashPhase::Red => &made.red,
            HitFlashPhase::White => &made.white,
        };
        for part in std::iter::once(owner).chain(children.iter_descendants(owner)) {
            let Ok((mut material, already)) = parts.get_mut(part) else {
                continue;
            };
            if already.is_none() {
                commands.entity(part).insert(FlashedPart {
                    owner,
                    original: material.0.clone(),
                });
            }
            if material.0 != *wanted {
                material.0 = wanted.clone();
            }
        }
    }
    for (part, was) in &flashed {
        if still_flashing.contains(&was.owner) {
            continue;
        }
        if let Ok((mut material, _)) = parts.get_mut(part) {
            material.0 = was.original.clone();
        }
        commands.entity(part).remove::<FlashedPart>();
    }
}

/// `visual.hit_flash <name>`.
pub(crate) fn hit_flash_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "name")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(HitFlash);
    Ok(CommandOutcome::Continue)
}

/// `assert.hit_flash <name> <red|white|none>`: the color the entity's parts are drawn in now.
pub(crate) fn assert_hit_flash_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let name: String = args.parse(0, "name")?;
    let expected: String = args.parse(1, "red|white|none")?;
    if !["red", "white", "none"].contains(&expected.as_str()) {
        return Err(args.failure("the flash is red, white or none"));
    }
    let owner = find_unique_entity_by_name(world, args, &name)?;
    let mut to_visit = vec![owner];
    let mut shown = "none";
    while let Some(entity) = to_visit.pop() {
        if world.get::<FlashedPart>(entity).is_some()
            && let Some(material) = world.get::<MeshMaterial3d<StandardMaterial>>(entity)
            && let Some(material) = world
                .resource::<Assets<StandardMaterial>>()
                .get(&material.0)
        {
            shown = if material.base_color == FLASH_WHITE {
                "white"
            } else {
                "red"
            };
        }
        if let Some(children) = world.get::<Children>(entity) {
            to_visit.extend(children.iter());
        }
    }
    if shown == expected {
        Ok(CommandOutcome::Continue)
    } else {
        Err(args.failure(format!("`{name}` is drawn {shown}, not {expected}")))
    }
}
