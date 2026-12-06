//! Draws the contract's `MaterialGlow`: every `StandardMaterial` part at or below the entity whose
//! glTF material name is listed gets its own copy of its material, with the original's emissive
//! light times the listed factor. Render only.
//!
//! A part keeps what it had first (`GlowPart::original`); while another system shows a different
//! material on it (a `HitFlash`), it is left alone and takes its glow back after. Removing the
//! component gives every part its original material back.

use bevy::gltf::GltfMaterialName;
use bevy::prelude::*;
use retreat_engine_api::{
    CommandArgs, CommandOutcome, CommandResult, MaterialGlow, MaterialGlowFactor,
};

use crate::entity_names::find_unique_entity_by_name;

/// On a glowing mesh part: its owner, the material it had and its own copy.
#[derive(Component)]
pub(crate) struct GlowPart {
    owner: Entity,
    material: String,
    original: Handle<StandardMaterial>,
    own: Handle<StandardMaterial>,
    /// The factor its copy shows now.
    factor: f32,
}

/// `original`'s material with its emissive light times `factor` (0 or more).
pub(crate) fn glowing_copy(original: &StandardMaterial, factor: f32) -> StandardMaterial {
    let mut copy = original.clone();
    let factor = factor.max(0.0);
    let light = original.emissive;
    copy.emissive = LinearRgba::new(
        light.red * factor,
        light.green * factor,
        light.blue * factor,
        light.alpha,
    );
    copy
}

// A system: its queries are its inputs.
#[allow(clippy::type_complexity)]
pub(crate) fn apply_material_glows(
    owners: Query<(Entity, &MaterialGlow)>,
    children: Query<&Children>,
    mut parts: Query<(
        Entity,
        &mut MeshMaterial3d<StandardMaterial>,
        &GltfMaterialName,
        Option<&mut GlowPart>,
    )>,
    mut materials: ResMut<Assets<StandardMaterial>>,
    mut commands: Commands,
) {
    for (owner, glow) in &owners {
        for part in children.iter_descendants(owner) {
            let Ok((_, mut shown, name, glow_part)) = parts.get_mut(part) else {
                continue;
            };
            let Some(factor) = glow.factor_of(&name.0) else {
                continue;
            };
            match glow_part {
                None => {
                    let Some(original) = materials.get(&shown.0).cloned() else {
                        continue;
                    };
                    let own = materials.add(glowing_copy(&original, factor));
                    commands.entity(part).insert(GlowPart {
                        owner,
                        material: name.0.clone(),
                        original: shown.0.clone(),
                        own: own.clone(),
                        factor,
                    });
                    shown.0 = own;
                }
                Some(mut glow_part) => {
                    if shown.0 == glow_part.original {
                        shown.0 = glow_part.own.clone();
                    }
                    if glow_part.factor != factor
                        && let Some(original) = materials.get(&glow_part.original).cloned()
                        && let Some(mut own) = materials.get_mut(&glow_part.own)
                    {
                        *own = glowing_copy(&original, factor);
                        glow_part.factor = factor;
                    }
                }
            }
        }
    }
    // Parts whose owner no longer glows get their own material back.
    for (part, mut shown, _, glow_part) in &mut parts {
        let Some(glow_part) = glow_part else {
            continue;
        };
        if owners.contains(glow_part.owner) {
            continue;
        }
        if shown.0 == glow_part.own {
            shown.0 = glow_part.original.clone();
        }
        commands.entity(part).remove::<GlowPart>();
    }
}

/// `visual.material_glow <name> <material> <factor>`: sets (or adds) one material's factor.
pub(crate) fn material_glow_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(3)?;
    let name: String = args.parse(0, "name")?;
    let material: String = args.parse(1, "material")?;
    let factor: f32 = args.parse(2, "factor")?;
    if !(factor.is_finite() && factor >= 0.0) {
        return Err(args.failure("the factor is 0 or more"));
    }
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let mut glow = world
        .get::<MaterialGlow>(entity)
        .cloned()
        .unwrap_or_default();
    glow.0.retain(|entry| entry.material != material);
    glow.0.push(MaterialGlowFactor { material, factor });
    world.entity_mut(entity).insert(glow);
    Ok(CommandOutcome::Continue)
}

/// `assert.material_glow <name> <material> <min> <max>`: every part of the entity's model with
/// that material is drawn with a factor from `min` to `max` (it fails while none is drawn yet).
pub(crate) fn assert_material_glow_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let name: String = args.parse(0, "name")?;
    let material: String = args.parse(1, "material")?;
    let min: f32 = args.parse(2, "min")?;
    let max: f32 = args.parse(3, "max")?;
    let owner = find_unique_entity_by_name(world, args, &name)?;
    let mut factors = Vec::new();
    let mut query = world.query::<&GlowPart>();
    for part in query.iter(world) {
        if part.owner == owner && part.material == material {
            factors.push(part.factor);
        }
    }
    if factors.is_empty() {
        return Err(args.failure(format!(
            "no part of `{name}` draws material `{material}` with a glow yet"
        )));
    }
    match factors.iter().find(|factor| !(min..=max).contains(*factor)) {
        None => Ok(CommandOutcome::Continue),
        Some(factor) => Err(args.failure(format!(
            "`{name}`'s `{material}` glows at {factor:.3}, not within {min} to {max}"
        ))),
    }
}
