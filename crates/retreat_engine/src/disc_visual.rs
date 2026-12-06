//! Draws the contract's `DiscVisual` as a child `<name>/disc`: a level, unlit, see-through disc or
//! ring (an area attack's warning circle). Render only.
//!
//! A full disc shares one unit circle mesh scaled to its radius (it may grow every frame for free);
//! a ring has its own annulus mesh, rebuilt when its radii change.

use bevy::light::NotShadowCaster;
use bevy::prelude::*;
use retreat_engine_api::{CommandArgs, CommandOutcome, CommandResult, DiscVisual};

use crate::entity_names::find_unique_entity_by_name;
use crate::visuals::VisualBase;

/// On the owner of a `DiscVisual`: its mesh child and what that was made from.
#[derive(Component)]
pub(crate) struct BuiltDisc {
    child: Entity,
    visual: DiscVisual,
}

/// The circle meshes lie in the XY plane facing +Z; this lays them level, facing up.
fn level() -> Quat {
    Quat::from_rotation_x(-std::f32::consts::FRAC_PI_2)
}

/// Where the child sits relative to its owner: level, and a full disc scaled to its radius.
fn disc_base(visual: &DiscVisual) -> Transform {
    let scale = if visual.inner_radius > 0.0 {
        1.0
    } else {
        visual.radius
    };
    Transform::from_rotation(level()).with_scale(Vec3::splat(scale))
}

fn disc_material(visual: &DiscVisual) -> StandardMaterial {
    StandardMaterial {
        base_color: visual.color.with_alpha(visual.opacity),
        alpha_mode: AlphaMode::Blend,
        unlit: true,
        double_sided: true,
        cull_mode: None,
        ..default()
    }
}

fn disc_mesh(
    visual: &DiscVisual,
    meshes: &mut Assets<Mesh>,
    unit: &mut Option<Handle<Mesh>>,
) -> Handle<Mesh> {
    if visual.inner_radius > 0.0 {
        meshes.add(Annulus::new(visual.inner_radius, visual.radius))
    } else {
        unit.get_or_insert_with(|| meshes.add(Circle::new(1.0)))
            .clone()
    }
}

// A system: its queries are its inputs.
#[allow(clippy::type_complexity)]
pub(crate) fn build_disc_visuals(
    mut owners: Query<(Entity, &Name, &DiscVisual, Option<&mut BuiltDisc>)>,
    mut removed: RemovedComponents<DiscVisual>,
    built: Query<&BuiltDisc, Without<DiscVisual>>,
    mut parts: Query<
        (
            &mut VisualBase,
            &mut Mesh3d,
            &MeshMaterial3d<StandardMaterial>,
        ),
        Without<DiscVisual>,
    >,
    (mut meshes, mut materials): (ResMut<Assets<Mesh>>, ResMut<Assets<StandardMaterial>>),
    mut unit: Local<Option<Handle<Mesh>>>,
    mut commands: Commands,
) {
    for owner in removed.read() {
        if let Ok(old) = built.get(owner) {
            commands.entity(old.child).despawn();
            commands.entity(owner).remove::<BuiltDisc>();
        }
    }
    for (owner, name, visual, old) in &mut owners {
        if visual.validate().is_err() {
            continue;
        }
        let base = disc_base(visual);
        let Some(mut old) = old else {
            let child = commands
                .spawn((
                    Name::new(format!("{}/disc", name.as_str())),
                    Mesh3d(disc_mesh(visual, &mut meshes, &mut unit)),
                    MeshMaterial3d(materials.add(disc_material(visual))),
                    base,
                    VisualBase(base),
                    NotShadowCaster,
                    ChildOf(owner),
                ))
                .id();
            commands.entity(owner).insert(BuiltDisc {
                child,
                visual: *visual,
            });
            continue;
        };
        if old.visual == *visual {
            continue;
        }
        let Ok((mut placed, mut mesh, material)) = parts.get_mut(old.child) else {
            continue;
        };
        placed.0 = base;
        let ring_changed = (old.visual.inner_radius > 0.0 || visual.inner_radius > 0.0)
            && (old.visual.radius, old.visual.inner_radius) != (visual.radius, visual.inner_radius);
        if ring_changed {
            mesh.0 = disc_mesh(visual, &mut meshes, &mut unit);
        }
        if (old.visual.color, old.visual.opacity) != (visual.color, visual.opacity)
            && let Some(mut found) = materials.get_mut(&material.0)
        {
            *found = disc_material(visual);
        }
        old.visual = *visual;
    }
}

/// `visual.set_disc <name> <radius> <inner_radius> <r> <g> <b> <opacity>`.
pub(crate) fn set_disc_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(7)?;
    let name: String = args.parse(0, "name")?;
    let number = |index, label| args.parse::<f32>(index, label);
    let disc = DiscVisual {
        radius: number(1, "radius")?,
        inner_radius: number(2, "inner_radius")?,
        color: Color::srgb(number(3, "r")?, number(4, "g")?, number(5, "b")?),
        opacity: number(6, "opacity")?,
    };
    disc.validate().map_err(|message| args.failure(message))?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(disc);
    Ok(CommandOutcome::Continue)
}

/// `assert.disc <name> <shown|gone> [radius]`: whether the entity draws a disc now (and its outer
/// radius, within 1 cm).
pub(crate) fn assert_disc_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    let count = args.rest(0).len();
    if !(2..=3).contains(&count) {
        return Err(args.failure("expected <name> <shown|gone> [radius]"));
    }
    let name: String = args.parse(0, "name")?;
    let expected: String = args.parse(1, "shown|gone")?;
    let entity = crate::entity_names::entities_named(world, &name)
        .first()
        .copied();
    let disc = entity.and_then(|entity| world.get::<DiscVisual>(entity).copied());
    match (expected.as_str(), disc) {
        ("gone", None) => Ok(CommandOutcome::Continue),
        ("gone", Some(_)) => Err(args.failure(format!("`{name}` still draws a disc"))),
        ("shown", None) => Err(args.failure(format!("`{name}` draws no disc"))),
        ("shown", Some(disc)) => {
            if count == 3 {
                let radius: f32 = args.parse(2, "radius")?;
                if (disc.radius - radius).abs() > 0.01 {
                    return Err(args.failure(format!(
                        "`{name}`'s disc has radius {:.3}, not {radius}",
                        disc.radius
                    )));
                }
            }
            Ok(CommandOutcome::Continue)
        }
        _ => Err(args.failure("the disc is shown or gone")),
    }
}
