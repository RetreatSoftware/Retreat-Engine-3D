//! Draws the contract's `CrystalVisual` as a child `<name>/crystal`: one pointed, faceted crystal
//! shard (2026-12-07, the Crystal Behemoth's Crystal Eruption; flat-topped boxes read as slabs).
//! Render only.
//!
//! Every crystal shares one unit shard mesh ([`unit_crystal_shard`]) scaled to its size, so it may
//! grow every frame for free. The material is the same glowing material as `BoxVisual`'s.

use bevy::asset::RenderAssetUsages;
use bevy::light::NotShadowCaster;
use bevy::mesh::PrimitiveTopology;
use bevy::prelude::*;
use retreat_engine_api::{CommandArgs, CommandOutcome, CommandResult, CrystalVisual};

use crate::entity_names::find_unique_entity_by_name;
use crate::visuals::{VisualBase, glowing_material};

/// How far out each of the six corners sits, as a share of the half width. Uneven on purpose, so
/// the facets differ in size and catch the light at different angles, like a grown crystal.
const CORNER_REACH: [f32; 6] = [1.0, 0.84, 0.96, 0.8, 1.0, 0.88];
/// The base ring's width as a share of the shoulder ring's: a shard is a little narrower where it
/// leaves the ground.
const BASE_SHARE: f32 = 0.82;
/// Where the straight sides end and the pyramid tip starts, from -0.5 (base) to 0.5 (tip).
const SHOULDER_Y: f32 = 0.12;
/// The tip leans a little off the axis, so the point is not perfectly centred.
const TIP: Vec3 = Vec3::new(0.05, 0.5, -0.04);

/// The unit shard as triangles: positions and one normal per triangle corner (flat shading, every
/// normal points out of the shard). It fits in a 1 x 1 x 1 box centred on the origin: the base at
/// y = -0.5, the tip at y = 0.5.
pub(crate) fn unit_crystal_shard() -> (Vec<[f32; 3]>, Vec<[f32; 3]>) {
    let ring = |y: f32, share: f32| -> Vec<Vec3> {
        (0..6)
            .map(|corner| {
                let angle = corner as f32 * std::f32::consts::TAU / 6.0;
                let reach = 0.5 * share * CORNER_REACH[corner];
                Vec3::new(angle.cos() * reach, y, angle.sin() * reach)
            })
            .collect()
    };
    let base = ring(-0.5, BASE_SHARE);
    let shoulder = ring(SHOULDER_Y, 1.0);
    let mut triangles: Vec<[Vec3; 3]> = Vec::new();
    for corner in 0..6 {
        let next = (corner + 1) % 6;
        triangles.push([base[corner], base[next], shoulder[next]]);
        triangles.push([base[corner], shoulder[next], shoulder[corner]]);
        triangles.push([shoulder[corner], shoulder[next], TIP]);
        triangles.push([base[next], base[corner], Vec3::new(0.0, -0.5, 0.0)]);
    }
    let mut positions = Vec::new();
    let mut normals = Vec::new();
    for triangle in triangles {
        let [a, mut b, mut c] = triangle;
        let centre = (a + b + c) / 3.0;
        // Out of the shard: away from its axis, and down for the bottom cap.
        let inside = Vec3::new(0.0, centre.y.clamp(-0.45, 0.45), 0.0);
        let mut normal = (b - a).cross(c - a).normalize();
        if normal.dot(centre - inside) < 0.0 {
            std::mem::swap(&mut b, &mut c);
            normal = -normal;
        }
        for point in [a, b, c] {
            positions.push(point.to_array());
            normals.push(normal.to_array());
        }
    }
    (positions, normals)
}

fn unit_crystal_mesh() -> Mesh {
    let (positions, normals) = unit_crystal_shard();
    Mesh::new(
        PrimitiveTopology::TriangleList,
        RenderAssetUsages::default(),
    )
    .with_inserted_attribute(Mesh::ATTRIBUTE_POSITION, positions)
    .with_inserted_attribute(Mesh::ATTRIBUTE_NORMAL, normals)
}

/// On the owner of a `CrystalVisual`: its mesh child and what that was made from.
#[derive(Component)]
pub(crate) struct BuiltCrystal {
    child: Entity,
    visual: CrystalVisual,
}

/// Draws `CrystalVisual` as a child `<name>/crystal`: one shared unit shard, scaled to the size.
// A system: its queries are its inputs.
#[allow(clippy::type_complexity)]
pub(crate) fn build_crystal_visuals(
    mut owners: Query<(Entity, &Name, &CrystalVisual, Option<&mut BuiltCrystal>)>,
    mut removed: RemovedComponents<CrystalVisual>,
    built: Query<&BuiltCrystal, Without<CrystalVisual>>,
    mut parts: Query<(&mut VisualBase, &MeshMaterial3d<StandardMaterial>), Without<CrystalVisual>>,
    (mut meshes, mut materials): (ResMut<Assets<Mesh>>, ResMut<Assets<StandardMaterial>>),
    mut unit: Local<Option<Handle<Mesh>>>,
    mut commands: Commands,
) {
    for owner in removed.read() {
        if let Ok(old) = built.get(owner) {
            commands.entity(old.child).despawn();
            commands.entity(owner).remove::<BuiltCrystal>();
        }
    }
    for (owner, name, visual, old) in &mut owners {
        let scale = Transform::from_scale(visual.size.max(Vec3::ZERO));
        let Some(mut old) = old else {
            let mesh = unit
                .get_or_insert_with(|| meshes.add(unit_crystal_mesh()))
                .clone();
            let child = commands
                .spawn((
                    Name::new(format!("{}/crystal", name.as_str())),
                    Mesh3d(mesh),
                    MeshMaterial3d(materials.add(glowing_material(visual.color, visual.glow))),
                    scale,
                    VisualBase(scale),
                    ChildOf(owner),
                ))
                .id();
            if visual.glow > 0.0 {
                // Something that shines casts no shadow.
                commands.entity(child).insert(NotShadowCaster);
            }
            commands.entity(owner).insert(BuiltCrystal {
                child,
                visual: *visual,
            });
            continue;
        };
        if old.visual == *visual {
            continue;
        }
        let Ok((mut base, material)) = parts.get_mut(old.child) else {
            continue;
        };
        base.0 = scale;
        if (old.visual.color, old.visual.glow) != (visual.color, visual.glow)
            && let Some(mut found) = materials.get_mut(&material.0)
        {
            *found = glowing_material(visual.color, visual.glow);
        }
        old.visual = *visual;
    }
}

/// `visual.set_crystal <name> <width> <height> <depth> <r> <g> <b> <glow>`.
pub(crate) fn set_crystal_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(8)?;
    let name: String = args.parse(0, "name")?;
    let number = |index, label| args.parse::<f32>(index, label);
    let crystal = CrystalVisual {
        size: Vec3::new(
            number(1, "width")?,
            number(2, "height")?,
            number(3, "depth")?,
        ),
        color: Color::srgb(number(4, "r")?, number(5, "g")?, number(6, "b")?),
        glow: number(7, "glow")?,
    };
    crystal
        .validate()
        .map_err(|message| args.failure(message))?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(crystal);
    Ok(CommandOutcome::Continue)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_unit_shard_fits_a_unit_box_ends_in_one_tip_and_every_facet_faces_out() {
        let (positions, normals) = unit_crystal_shard();
        assert_eq!(positions.len(), normals.len());
        assert_eq!(positions.len() % 3, 0, "whole triangles");
        let points: Vec<Vec3> = positions.iter().map(|p| Vec3::from_array(*p)).collect();
        for point in &points {
            assert!(point.abs().max_element() <= 0.5 + 1e-5, "{point}");
        }
        let top = points.iter().map(|p| p.y).fold(f32::MIN, f32::max);
        let bottom = points.iter().map(|p| p.y).fold(f32::MAX, f32::min);
        assert!((top - 0.5).abs() < 1e-5 && (bottom + 0.5).abs() < 1e-5);
        let at_top = points.iter().filter(|p| p.y > 0.49).count();
        assert_eq!(
            at_top, 6,
            "only the six tip facets reach the top: a point, not a flat top"
        );
        for (triangle, normal) in points.chunks(3).zip(normals.chunks(3)) {
            let normal = Vec3::from_array(normal[0]);
            let wound = (triangle[1] - triangle[0]).cross(triangle[2] - triangle[0]);
            assert!(wound.dot(normal) > 0.0, "the winding matches the normal");
            let centre = (triangle[0] + triangle[1] + triangle[2]) / 3.0;
            let outward = if centre.y < -0.49 {
                Vec3::NEG_Y
            } else {
                Vec3::new(centre.x, 0.0, centre.z)
            };
            assert!(normal.dot(outward) > 0.0, "{triangle:?} faces in");
        }
    }
}
