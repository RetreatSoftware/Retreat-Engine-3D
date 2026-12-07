//! Draws the contract's `GroundRectVisual` as a child `<name>/rect`: a level, unlit, see-through
//! rectangle (a frontal area attack's warning, 2026-12-07, the Crystal Behemoth's Double Slam).
//! Render only.
//!
//! Every rectangle shares one unit square mesh scaled to its size, so it may grow every frame for
//! free; the owner's own rotation turns it about the up axis.

use bevy::light::NotShadowCaster;
use bevy::prelude::*;
use retreat_engine_api::{CommandArgs, CommandOutcome, CommandResult, GroundRectVisual};

use crate::entity_names::find_unique_entity_by_name;
use crate::visuals::VisualBase;

/// On the owner of a `GroundRectVisual`: its mesh child and what that was made from.
#[derive(Component)]
pub(crate) struct BuiltGroundRect {
    child: Entity,
    visual: GroundRectVisual,
}

/// The unit square lies in the XY plane facing +Z; this lays it level, facing up, so its X stays
/// the owner's X and its Y becomes the owner's Z (the length).
fn level() -> Quat {
    Quat::from_rotation_x(-std::f32::consts::FRAC_PI_2)
}

/// Where the child sits relative to its owner: level, scaled to the width and the length.
pub(crate) fn ground_rect_base(visual: &GroundRectVisual) -> Transform {
    Transform::from_rotation(level()).with_scale(Vec3::new(visual.size.x, visual.size.y, 1.0))
}

fn ground_rect_material(visual: &GroundRectVisual) -> StandardMaterial {
    StandardMaterial {
        base_color: visual.color.with_alpha(visual.opacity),
        alpha_mode: AlphaMode::Blend,
        unlit: true,
        double_sided: true,
        cull_mode: None,
        ..default()
    }
}

// A system: its queries are its inputs.
#[allow(clippy::type_complexity)]
pub(crate) fn build_ground_rect_visuals(
    mut owners: Query<(
        Entity,
        &Name,
        &GroundRectVisual,
        Option<&mut BuiltGroundRect>,
    )>,
    mut removed: RemovedComponents<GroundRectVisual>,
    built: Query<&BuiltGroundRect, Without<GroundRectVisual>>,
    mut parts: Query<
        (&mut VisualBase, &MeshMaterial3d<StandardMaterial>),
        Without<GroundRectVisual>,
    >,
    (mut meshes, mut materials): (ResMut<Assets<Mesh>>, ResMut<Assets<StandardMaterial>>),
    mut unit: Local<Option<Handle<Mesh>>>,
    mut commands: Commands,
) {
    for owner in removed.read() {
        if let Ok(old) = built.get(owner) {
            commands.entity(old.child).despawn();
            commands.entity(owner).remove::<BuiltGroundRect>();
        }
    }
    for (owner, name, visual, old) in &mut owners {
        if visual.validate().is_err() {
            continue;
        }
        let base = ground_rect_base(visual);
        let Some(mut old) = old else {
            let mesh = unit
                .get_or_insert_with(|| meshes.add(Rectangle::new(1.0, 1.0)))
                .clone();
            let child = commands
                .spawn((
                    Name::new(format!("{}/rect", name.as_str())),
                    Mesh3d(mesh),
                    MeshMaterial3d(materials.add(ground_rect_material(visual))),
                    base,
                    VisualBase(base),
                    NotShadowCaster,
                    ChildOf(owner),
                ))
                .id();
            commands.entity(owner).insert(BuiltGroundRect {
                child,
                visual: *visual,
            });
            continue;
        };
        if old.visual == *visual {
            continue;
        }
        let Ok((mut placed, material)) = parts.get_mut(old.child) else {
            continue;
        };
        placed.0 = base;
        if (old.visual.color, old.visual.opacity) != (visual.color, visual.opacity)
            && let Some(mut found) = materials.get_mut(&material.0)
        {
            *found = ground_rect_material(visual);
        }
        old.visual = *visual;
    }
}

/// `visual.set_ground_rect <name> <width> <length> <r> <g> <b> <opacity>`.
pub(crate) fn set_ground_rect_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(7)?;
    let name: String = args.parse(0, "name")?;
    let number = |index, label| args.parse::<f32>(index, label);
    let rect = GroundRectVisual {
        size: Vec2::new(number(1, "width")?, number(2, "length")?),
        color: Color::srgb(number(3, "r")?, number(4, "g")?, number(5, "b")?),
        opacity: number(6, "opacity")?,
    };
    rect.validate().map_err(|message| args.failure(message))?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(rect);
    Ok(CommandOutcome::Continue)
}

/// `assert.ground_rect <name> <shown|gone> [width length]`: whether the entity draws a ground
/// rectangle now (and its size, within 1 cm).
pub(crate) fn assert_ground_rect_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    let count = args.rest(0).len();
    if count != 2 && count != 4 {
        return Err(args.failure("expected <name> <shown|gone> [width length]"));
    }
    let name: String = args.parse(0, "name")?;
    let expected: String = args.parse(1, "shown|gone")?;
    let entity = crate::entity_names::entities_named(world, &name)
        .first()
        .copied();
    let rect = entity.and_then(|entity| world.get::<GroundRectVisual>(entity).copied());
    match (expected.as_str(), rect) {
        ("gone", None) => Ok(CommandOutcome::Continue),
        ("gone", Some(_)) => Err(args.failure(format!("`{name}` still draws a ground rectangle"))),
        ("shown", None) => Err(args.failure(format!("`{name}` draws no ground rectangle"))),
        ("shown", Some(rect)) => {
            if count == 4 {
                let wanted = Vec2::new(args.parse(2, "width")?, args.parse(3, "length")?);
                if (rect.size - wanted).abs().max_element() > 0.01 {
                    return Err(args.failure(format!(
                        "`{name}`'s ground rectangle is {:.3} x {:.3}, not {} x {}",
                        rect.size.x, rect.size.y, wanted.x, wanted.y
                    )));
                }
            }
            Ok(CommandOutcome::Continue)
        }
        _ => Err(args.failure("the ground rectangle is shown or gone")),
    }
}
