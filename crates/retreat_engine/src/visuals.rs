//! Draws what the contract's `visuals.rs` describes: `EntityColor` and `CharacterVisual`. Render
//! only: nothing here changes the simulation.
//!
//! - A character's visual is a child entity `<name>/visual`: a glTF model (loaded like
//!   `model.spawn`, so a script waits for it) or the body's shape with a nose block. The owner's
//!   own mesh is removed.
//! - A model that fails to load fails the script and is not retried until the path changes.
//! - Colors are applied copy-on-write to every material at or below the entity, also to parts that
//!   appear later (a model that finishes loading).
//!
//! - `CharacterOutfit` adds worn models and hides replaced parts (`character_outfit.rs`).
//! - `HideVisuals` hides an entity and everything below it.
//! - `CrystalVisual` is a child `<name>/crystal`, a pointed faceted shard (`crystal_visual.rs`).
//! - `SphereVisual` is a child `<name>/sphere`, `BoxVisual` a child `<name>/box`, `DiscVisual` a
//!   child `<name>/disc` (`disc_visual.rs`).
//! - `MaterialGlow` scales named glTF materials' emissive light (`material_glow.rs`).
//! - Every visual child keeps its place relative to its owner in `VisualBase`; one system writes its
//!   `Transform` from that and the owner's `VisualMotion`.
//!
//! Commands: `visual.set_color|set_color_flat <name> <r> <g> <b>`, `visual.hide|show <name>`,
//! `visual.set_sphere <name> <radius> <r> <g> <b> <glow>`,
//! `visual.set_box <name> <width> <height> <depth> <r> <g> <b> <glow>`,
//! `visual.set_crystal <name> <width> <height> <depth> <r> <g> <b> <glow>`,
//! `visual.set_motion <name> <turn> <bob_height> <bob_seconds>`, `visual.spawn_prop <name> <x> <y> <z>`
//! (a synced entity without a body, for scripts),
//! `visual.set_character <name> <model|shape> <scale> <offset_y> <yaw>`,
//! `visual.hit_flash <name>`, `assert.hit_flash <name> <red|white|none>` (`hit_flash.rs`),
//! `visual.set_disc <name> <radius> <inner_radius> <r> <g> <b> <opacity>`,
//! `assert.disc <name> <shown|gone> [radius]`, `visual.material_glow <name> <material> <factor>`,
//! `assert.material_glow <name> <material> <min> <max>`,
//! `visual.play <name> <clip> <speed>`, `visual.use_clips <name> <path>`, `assert.visual_ready <name>`.

use bevy::light::NotShadowCaster;
use bevy::prelude::*;
use retreat_engine_api::{
    AnimationPlayback, AnimationSetup, AppCommandExt, BoxVisual, CharacterVisual, ClipPlayback,
    CommandArgs, CommandOutcome, CommandResult, EntityColor, EntityColorFlat, HideVisuals, NetPose,
    PhysicsBody, PhysicsShape, RetiredEntity, SphereVisual, VisualMotion,
};

use crate::entity_names::{ensure_name_is_free, find_unique_entity_by_name};
use crate::model::{is_model_loading, spawn_model};
use crate::platform::HAS_FILE_SYSTEM;

/// Color of a plain shape before any `EntityColor`.
const SHAPE_COLOR: Color = Color::srgb(0.75, 0.75, 0.78);
/// Suffix of a visual's name.
pub const VISUAL_NAME_SUFFIX: &str = "/visual";

/// On a visual child: where it sits relative to its owner before any `VisualMotion`.
#[derive(Component, Clone, Copy)]
pub(crate) struct VisualBase(pub(crate) Transform);

/// On the owner: what its visual child was built from.
#[derive(Component)]
struct BuiltVisual {
    model: Option<String>,
    child: Entity,
    clips: Vec<ClipPlayback>,
}

/// On a mesh entity: the color applied to it and the material made for that.
#[derive(Component)]
struct AppliedColor {
    color: Color,
    flat: bool,
    material: Handle<StandardMaterial>,
}

pub struct VisualsPlugin;

impl Plugin for VisualsPlugin {
    fn build(&self, app: &mut App) {
        app.add_systems(
            Update,
            (
                (
                    remove_dropped_character_visuals,
                    build_character_visuals,
                    crate::character_outfit::build_character_outfits,
                )
                    .chain(),
                build_sphere_visuals,
                build_box_visuals,
                crate::crystal_visual::build_crystal_visuals,
                crate::disc_visual::build_disc_visuals,
                crate::ground_rect_visual::build_ground_rect_visuals,
                move_visuals,
                apply_entity_colors,
                crate::material_glow::apply_material_glows,
                crate::hit_flash::apply_hit_flashes,
                apply_hidden_visuals,
            )
                .chain()
                // An app that never draws builds no looks (`NothingDrawn`).
                .run_if(not(resource_exists::<crate::NothingDrawn>)),
        )
        .register_command(
            "visual.set_color",
            "visual.set_color <name> <red> <green> <blue>",
            set_color_command,
        )
        .register_command(
            "visual.set_color_flat",
            "visual.set_color_flat <name> <red> <green> <blue>",
            set_color_flat_command,
        )
        .register_command(
            "visual.hit_flash",
            "visual.hit_flash <name>",
            crate::hit_flash::hit_flash_command,
        )
        .register_command(
            "assert.hit_flash",
            "assert.hit_flash <name> <red|white|none>",
            crate::hit_flash::assert_hit_flash_command,
        )
        .register_command(
            "visual.set_sphere",
            "visual.set_sphere <name> <radius> <red> <green> <blue> <glow>",
            set_sphere_command,
        )
        .register_command(
            "visual.set_box",
            "visual.set_box <name> <width> <height> <depth> <red> <green> <blue> <glow>",
            set_box_command,
        )
        .register_command(
            "visual.set_disc",
            "visual.set_disc <name> <radius> <inner_radius> <red> <green> <blue> <opacity>",
            crate::disc_visual::set_disc_command,
        )
        .register_command(
            "assert.disc",
            "assert.disc <name> <shown|gone> [radius]",
            crate::disc_visual::assert_disc_command,
        )
        .register_command(
            "visual.set_crystal",
            "visual.set_crystal <name> <width> <height> <depth> <red> <green> <blue> <glow>",
            crate::crystal_visual::set_crystal_command,
        )
        .register_command(
            "visual.set_ground_rect",
            "visual.set_ground_rect <name> <width> <length> <red> <green> <blue> <opacity>",
            crate::ground_rect_visual::set_ground_rect_command,
        )
        .register_command(
            "assert.ground_rect",
            "assert.ground_rect <name> <shown|gone> [width length]",
            crate::ground_rect_visual::assert_ground_rect_command,
        )
        .register_command(
            "visual.material_glow",
            "visual.material_glow <name> <material> <factor>",
            crate::material_glow::material_glow_command,
        )
        .register_command(
            "assert.material_glow",
            "assert.material_glow <name> <material> <min> <max>",
            crate::material_glow::assert_material_glow_command,
        )
        .register_command(
            "visual.set_motion",
            "visual.set_motion <name> <turn> <bob_height> <bob_seconds>",
            set_motion_command,
        )
        .register_command(
            "visual.spawn_prop",
            "visual.spawn_prop <name> <x> <y> <z>",
            spawn_prop_command,
        )
        .register_command("visual.hide", "visual.hide <name>", hide_command)
        .register_command("visual.show", "visual.show <name>", show_command)
        .register_command(
            "visual.set_character",
            "visual.set_character <name> <model|shape> <scale> <offset_y> <yaw>",
            set_character_command,
        )
        .register_command(
            "visual.play",
            "visual.play <name> <clip> <speed>",
            play_command,
        )
        .register_command(
            "visual.use_clips",
            "visual.use_clips <name> <path>",
            use_clips_command,
        )
        .register_command(
            "assert.visual_ready",
            "assert.visual_ready <name>",
            assert_ready_command,
        )
        .register_command(
            "visual.attach",
            "visual.attach <name> <model> <joint|skinned>",
            crate::character_outfit::attach_command,
        )
        .register_command(
            "visual.hide_part",
            "visual.hide_part <name> <part>",
            crate::character_outfit::hide_part_command,
        )
        .register_command(
            "visual.clear_outfit",
            "visual.clear_outfit <name>",
            crate::character_outfit::clear_outfit_command,
        )
        .register_command(
            "assert.outfit_ready",
            "assert.outfit_ready <name> <pieces>",
            crate::character_outfit::assert_outfit_ready_command,
        )
        .register_command(
            "assert.part_hidden",
            "assert.part_hidden <name> <part> <true|false>",
            crate::character_outfit::assert_part_hidden_command,
        );
    }
}

/// The built visual child of `owner` (its model entity), if any.
pub(crate) fn visual_child_of(world: &World, owner: Entity) -> Option<Entity> {
    world
        .get::<BuiltVisual>(owner)
        .map(|built| built.child)
        .filter(|child| world.get_entity(*child).is_ok())
}

fn visual_transform(visual: &CharacterVisual) -> Transform {
    Transform {
        translation: visual.offset,
        rotation: Quat::from_rotation_y(visual.yaw),
        scale: Vec3::splat(visual.scale),
    }
}

/// A `CharacterVisual` taken off its owner takes its visual child with it, so the model's assets
/// can be freed (scaling plan S2: a module stops drawing a monster whose area's art is not wanted).
fn remove_dropped_character_visuals(world: &mut World) {
    let mut query = world.query_filtered::<(Entity, &BuiltVisual), Without<CharacterVisual>>();
    let dropped: Vec<(Entity, Entity)> = query
        .iter(world)
        .map(|(owner, built)| (owner, built.child))
        .collect();
    for (owner, child) in dropped {
        if world.get_entity(child).is_ok() {
            world.despawn(child);
        }
        world.entity_mut(owner).remove::<BuiltVisual>();
    }
}

fn build_character_visuals(world: &mut World) {
    let mut query = world.query::<(Entity, &Name, &CharacterVisual)>();
    let owners: Vec<(Entity, String, CharacterVisual)> = query
        .iter(world)
        .map(|(entity, name, visual)| (entity, name.as_str().to_string(), visual.clone()))
        .collect();
    for (owner, name, visual) in owners {
        let built = world
            .get::<BuiltVisual>(owner)
            .map(|built| (built.model.clone(), built.child));
        let child = match built {
            Some((model, child)) if model == visual.model => child,
            old => {
                if let Some((_, child)) = old
                    && world.get_entity(child).is_ok()
                {
                    world.despawn(child);
                }
                // The visual replaces whatever the entity drew itself.
                world
                    .entity_mut(owner)
                    .remove::<(Mesh3d, MeshMaterial3d<StandardMaterial>)>();
                let child = build_child(world, owner, &name, &visual);
                world.entity_mut(owner).insert(BuiltVisual {
                    model: visual.model.clone(),
                    child,
                    clips: Vec::new(),
                });
                child
            }
        };
        // A model that failed to load is gone.
        if world.get_entity(child).is_err() {
            continue;
        }
        if let Some(mut base) = world.get_mut::<VisualBase>(child) {
            base.0 = visual_transform(&visual);
        }
        // Where the model's clips come from and its masks (a change rebuilds its rig).
        if visual.model.is_some() && world.get::<AnimationSetup>(child) != Some(&visual.animation) {
            world.entity_mut(child).insert(visual.animation.clone());
        }
        let changed = world
            .get::<BuiltVisual>(owner)
            .is_some_and(|built| built.clips != visual.clips);
        if changed {
            world.entity_mut(child).insert(AnimationPlayback {
                clips: visual.clips.clone(),
            });
            if let Some(mut built) = world.get_mut::<BuiltVisual>(owner) {
                built.clips = visual.clips;
            }
        }
    }
}

/// Spawns the visual child; a bad model path is reported and gives an empty child.
fn build_child(world: &mut World, owner: Entity, name: &str, visual: &CharacterVisual) -> Entity {
    let child_name = format!("{name}{VISUAL_NAME_SUFFIX}");
    let transform = visual_transform(visual);
    let child = match &visual.model {
        Some(path) => match spawn_model(world, &child_name, path, transform, HAS_FILE_SYSTEM) {
            Ok(child) => child,
            Err(message) => {
                error!("the visual of `{name}`: {message}");
                crate::command_script::fail_running_script(
                    world,
                    format!("the visual of `{name}`: {message}"),
                );
                world.spawn((Name::new(child_name), transform)).id()
            }
        },
        None => spawn_shape(world, owner, child_name, transform),
    };
    world.entity_mut(owner).insert_if_new(Visibility::default());
    world
        .entity_mut(child)
        .insert((ChildOf(owner), VisualBase(transform)));
    child
}

/// The body's shape (a capsule without a body), with a nose towards -Z.
fn spawn_shape(world: &mut World, owner: Entity, name: String, transform: Transform) -> Entity {
    let shape = world.get::<PhysicsBody>(owner).map_or(
        PhysicsShape::Capsule {
            half_height: 0.5,
            radius: 0.4,
        },
        |body| body.shape,
    );
    let (mesh, front, height): (Mesh, f32, f32) = match shape {
        PhysicsShape::Cuboid { half_extents } => (
            Cuboid::from_size(half_extents * 2.0).into(),
            half_extents.z,
            half_extents.y,
        ),
        PhysicsShape::Ball { radius } => (Sphere::new(radius).into(), radius, 0.0),
        PhysicsShape::Capsule {
            half_height,
            radius,
        } => (
            Capsule3d::new(radius, half_height * 2.0).into(),
            radius,
            half_height,
        ),
    };
    let nose = Cuboid::new(front * 0.8, front * 0.4, front * 0.5);
    let mut meshes = world.resource_mut::<Assets<Mesh>>();
    let (mesh, nose) = (meshes.add(mesh), meshes.add(nose));
    let mut materials = world.resource_mut::<Assets<StandardMaterial>>();
    let material = materials.add(SHAPE_COLOR);
    let nose_material = materials.add(Color::srgb(0.15, 0.15, 0.18));
    let body = world
        .spawn((
            Name::new(name.clone()),
            Mesh3d(mesh),
            MeshMaterial3d(material),
            transform,
        ))
        .id();
    world.spawn((
        Name::new(format!("{name}/nose")),
        Mesh3d(nose),
        MeshMaterial3d(nose_material),
        Transform::from_xyz(0.0, height * 0.6, -front),
        ChildOf(body),
        // The nose keeps its color, so the facing stays visible.
        KeepsColor,
    ));
    body
}

/// On the owner of a `SphereVisual`: its mesh child and what that was made from.
#[derive(Component)]
struct BuiltSphere {
    child: Entity,
    visual: SphereVisual,
}

pub(crate) fn glowing_material(color: Color, glow: f32) -> StandardMaterial {
    StandardMaterial {
        base_color: color,
        emissive: color.to_linear() * glow,
        ..default()
    }
}

/// Draws `SphereVisual` as a child `<name>/sphere`: one shared unit mesh, scaled to the radius.
fn build_sphere_visuals(
    mut owners: Query<(Entity, &Name, &SphereVisual, Option<&mut BuiltSphere>)>,
    mut removed: RemovedComponents<SphereVisual>,
    built: Query<&BuiltSphere, Without<SphereVisual>>,
    mut parts: Query<(&mut VisualBase, &MeshMaterial3d<StandardMaterial>), Without<SphereVisual>>,
    (mut meshes, mut materials): (ResMut<Assets<Mesh>>, ResMut<Assets<StandardMaterial>>),
    mut unit: Local<Option<Handle<Mesh>>>,
    mut commands: Commands,
) {
    for owner in removed.read() {
        if let Ok(sphere) = built.get(owner) {
            commands.entity(sphere.child).despawn();
            commands.entity(owner).remove::<BuiltSphere>();
        }
    }
    for (owner, name, visual, sphere) in &mut owners {
        let scale = Transform::from_scale(Vec3::splat(visual.radius.max(0.0)));
        let Some(mut sphere) = sphere else {
            let mesh = unit
                .get_or_insert_with(|| meshes.add(Sphere::new(1.0)))
                .clone();
            let child = commands
                .spawn((
                    Name::new(format!("{}/sphere", name.as_str())),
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
            commands.entity(owner).insert(BuiltSphere {
                child,
                visual: *visual,
            });
            continue;
        };
        if sphere.visual == *visual {
            continue;
        }
        let Ok((mut base, material)) = parts.get_mut(sphere.child) else {
            continue;
        };
        base.0 = scale;
        if (sphere.visual.color, sphere.visual.glow) != (visual.color, visual.glow)
            && let Some(mut found) = materials.get_mut(&material.0)
        {
            *found = glowing_material(visual.color, visual.glow);
        }
        sphere.visual = *visual;
    }
}

/// On the owner of a `BoxVisual`: its mesh child and what that was made from.
#[derive(Component)]
struct BuiltBox {
    child: Entity,
    visual: BoxVisual,
}

/// Draws `BoxVisual` as a child `<name>/box`: one shared unit mesh, scaled to the size.
fn build_box_visuals(
    mut owners: Query<(Entity, &Name, &BoxVisual, Option<&mut BuiltBox>)>,
    mut removed: RemovedComponents<BoxVisual>,
    built: Query<&BuiltBox, Without<BoxVisual>>,
    mut parts: Query<(&mut VisualBase, &MeshMaterial3d<StandardMaterial>), Without<BoxVisual>>,
    (mut meshes, mut materials): (ResMut<Assets<Mesh>>, ResMut<Assets<StandardMaterial>>),
    mut unit: Local<Option<Handle<Mesh>>>,
    mut commands: Commands,
) {
    for owner in removed.read() {
        if let Ok(old) = built.get(owner) {
            commands.entity(old.child).despawn();
            commands.entity(owner).remove::<BuiltBox>();
        }
    }
    for (owner, name, visual, old) in &mut owners {
        let scale = Transform::from_scale(visual.size.max(Vec3::ZERO));
        let Some(mut old) = old else {
            let mesh = unit
                .get_or_insert_with(|| meshes.add(Cuboid::from_length(1.0)))
                .clone();
            let child = commands
                .spawn((
                    Name::new(format!("{}/box", name.as_str())),
                    Mesh3d(mesh),
                    MeshMaterial3d(materials.add(glowing_material(visual.color, visual.glow))),
                    scale,
                    VisualBase(scale),
                    ChildOf(owner),
                ))
                .id();
            if visual.glow > 0.0 {
                commands.entity(child).insert(NotShadowCaster);
            }
            commands.entity(owner).insert(BuiltBox {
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

/// Places every visual child: its base, turned and lifted by its owner's `VisualMotion`.
fn move_visuals(
    time: Res<Time<Fixed>>,
    owners: Query<&VisualMotion>,
    mut children: Query<(&VisualBase, &ChildOf, &mut Transform)>,
) {
    // As animation poses: the fixed clock, plus the part of a tick drawn (zero under scripts).
    let seconds = time.elapsed().as_secs_f64() + time.overstep().as_secs_f64();
    for (base, parent, mut transform) in &mut children {
        let wanted = owners
            .get(parent.parent())
            .map_or(base.0, |motion| motion.applied(base.0, seconds));
        transform.set_if_neq(wanted);
    }
}

fn set_box_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(8)?;
    let name: String = args.parse(0, "name")?;
    let number = |index, label| args.parse::<f32>(index, label);
    let size = Vec3::new(
        number(1, "width")?,
        number(2, "height")?,
        number(3, "depth")?,
    );
    let color = Color::srgb(number(4, "r")?, number(5, "g")?, number(6, "b")?);
    let glow = number(7, "glow")?;
    if !(size.is_finite() && size.min_element() > 0.0 && glow.is_finite() && glow >= 0.0) {
        return Err(args.failure("the size is positive and the glow not negative"));
    }
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world
        .entity_mut(entity)
        .insert(BoxVisual { size, color, glow });
    Ok(CommandOutcome::Continue)
}

fn set_motion_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let name: String = args.parse(0, "name")?;
    let motion = VisualMotion {
        turn: args.parse(1, "turn")?,
        bob_height: args.parse(2, "bob_height")?,
        bob_seconds: args.parse(3, "bob_seconds")?,
    };
    motion.validate().map_err(|message| args.failure(message))?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(motion);
    Ok(CommandOutcome::Continue)
}

fn spawn_prop_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let name: String = args.parse(0, "name")?;
    let number = |index, label| args.parse::<f32>(index, label);
    let place = Vec3::new(number(1, "x")?, number(2, "y")?, number(3, "z")?);
    if !place.is_finite() {
        return Err(args.failure("the position is finite"));
    }
    ensure_name_is_free(world, args, &name)?;
    world.spawn((
        Name::new(name),
        NetPose::at(place),
        Transform::from_translation(place),
    ));
    Ok(CommandOutcome::Continue)
}

/// `visual.set_sphere <name> <radius> <r> <g> <b> <glow>`.
fn set_sphere_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(6)?;
    let name: String = args.parse(0, "name")?;
    let number = |index, label| args.parse::<f32>(index, label);
    let radius = number(1, "radius")?;
    let color = Color::srgb(number(2, "r")?, number(3, "g")?, number(4, "b")?);
    let glow = number(5, "glow")?;
    if !(radius.is_finite() && radius > 0.0 && glow.is_finite() && glow >= 0.0) {
        return Err(args.failure("the radius is positive and the glow not negative"));
    }
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(SphereVisual {
        radius,
        color,
        glow,
    });
    Ok(CommandOutcome::Continue)
}

/// A part `EntityColor` leaves alone.
#[derive(Component)]
struct KeepsColor;

// A system: its queries are its inputs.
#[allow(clippy::type_complexity)]
fn apply_entity_colors(
    colored: Query<(Entity, &EntityColor, Has<EntityColorFlat>)>,
    children: Query<&Children>,
    mut parts: Query<
        (
            &mut MeshMaterial3d<StandardMaterial>,
            Option<&mut AppliedColor>,
        ),
        // A flashing part is colored again once its flash has ended.
        (Without<KeepsColor>, Without<crate::hit_flash::FlashedPart>),
    >,
    mut materials: ResMut<Assets<StandardMaterial>>,
    mut commands: Commands,
) {
    for (owner, color, flat) in &colored {
        for part in std::iter::once(owner).chain(children.iter_descendants(owner)) {
            let Ok((mut material, applied)) = parts.get_mut(part) else {
                continue;
            };
            if applied.as_ref().is_some_and(|applied| {
                applied.color == color.0 && applied.flat == flat && applied.material == material.0
            }) {
                continue;
            }
            let Some(mut copy) = materials.get(&material.0).cloned() else {
                continue;
            };
            copy.base_color = color.0;
            if flat {
                copy.base_color_texture = None;
            }
            material.0 = materials.add(copy);
            let record = AppliedColor {
                color: color.0,
                flat,
                material: material.0.clone(),
            };
            commands.entity(part).insert(record);
        }
    }
}

fn set_color_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let name: String = args.parse(0, "name")?;
    let channel = |index, label| args.parse::<f32>(index, label);
    let (red, green, blue) = (
        channel(1, "red")?,
        channel(2, "green")?,
        channel(3, "blue")?,
    );
    if ![red, green, blue]
        .iter()
        .all(|value| (0.0..=1.0).contains(value))
    {
        return Err(args.failure("colors are between 0 and 1"));
    }
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world
        .entity_mut(entity)
        .insert(EntityColor(Color::srgb(red, green, blue)));
    Ok(CommandOutcome::Continue)
}

fn set_character_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(5)?;
    let name: String = args.parse(0, "name")?;
    let model: String = args.parse(1, "model")?;
    let scale: f32 = args.parse(2, "scale")?;
    let offset_y: f32 = args.parse(3, "offset_y")?;
    let yaw: f32 = args.parse(4, "yaw")?;
    if !(scale.is_finite() && scale > 0.0 && offset_y.is_finite() && yaw.is_finite()) {
        return Err(args.failure("the scale is positive and every number finite"));
    }
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let (clips, animation) = world
        .get::<CharacterVisual>(entity)
        .map(|visual| (visual.clips.clone(), visual.animation.clone()))
        .unwrap_or_default();
    world.entity_mut(entity).insert(CharacterVisual {
        model: (model != "shape").then_some(model),
        scale,
        offset: Vec3::new(0.0, offset_y, 0.0),
        yaw,
        clips,
        animation,
    });
    Ok(CommandOutcome::Continue)
}

/// `visual.use_clips <name> <path>`: the character's model plays the clips of another glTF file
/// (`CharacterVisual::animation.clips_from`), as a module's layered character does.
fn use_clips_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let name: String = args.parse(0, "name")?;
    let path: String = args.parse(1, "path")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let Some(mut visual) = world.get_mut::<CharacterVisual>(entity) else {
        return Err(args.failure(format!(
            "`{name}` has no character visual; run `visual.set_character` first"
        )));
    };
    visual.animation.clips_from = Some(path);
    Ok(CommandOutcome::Continue)
}

fn play_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(3)?;
    let name: String = args.parse(0, "name")?;
    let clip: String = args.parse(1, "clip")?;
    let speed: f32 = args.parse(2, "speed")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let Some(mut visual) = world.get_mut::<CharacterVisual>(entity) else {
        return Err(args.failure(format!(
            "`{name}` has no character visual; run `visual.set_character` first"
        )));
    };
    visual.clips = vec![ClipPlayback {
        speed,
        ..ClipPlayback::looping(clip)
    }];
    Ok(CommandOutcome::Continue)
}

/// Hides entities with `HideVisuals` and shows them again when it is removed (a retired entity
/// stays hidden).
fn apply_hidden_visuals(
    mut commands: Commands,
    hidden: Query<(Entity, Option<&Visibility>), With<HideVisuals>>,
    mut shown_again: RemovedComponents<HideVisuals>,
    retired: Query<(), With<RetiredEntity>>,
    alive: Query<()>,
) {
    for entity in shown_again.read() {
        if alive.contains(entity) && !hidden.contains(entity) && !retired.contains(entity) {
            commands.entity(entity).insert(Visibility::Inherited);
        }
    }
    for (entity, visibility) in &hidden {
        if visibility != Some(&Visibility::Hidden) {
            commands.entity(entity).insert(Visibility::Hidden);
        }
    }
}

fn hide_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "name")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(HideVisuals);
    Ok(CommandOutcome::Continue)
}

fn show_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "name")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).remove::<HideVisuals>();
    Ok(CommandOutcome::Continue)
}

/// `visual.set_color_flat <name> <r> <g> <b>`: like `visual.set_color`, without the texture.
fn set_color_flat_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    set_color_command(world, args)?;
    let name: String = args.parse(0, "name")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    world.entity_mut(entity).insert(EntityColorFlat);
    Ok(CommandOutcome::Continue)
}

/// `assert.visual_ready <name>`: its visual is built and its model loaded.
fn assert_ready_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "name")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let child = world.get::<BuiltVisual>(entity).map(|built| built.child);
    match child {
        Some(child) if world.get_entity(child).is_ok() && !is_model_loading(world, child) => {
            Ok(CommandOutcome::Continue)
        }
        _ => Err(args.failure(format!("the visual of `{name}` is not ready"))),
    }
}
