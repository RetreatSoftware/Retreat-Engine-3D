//! Cameras, engine side: maps the contract's `GameCamera` onto Bevy's camera components, in this
//! one file. `GameCamera` requires `Camera3d` and `Transform`, so a camera exists (and the
//! headless offscreen redirect finds it) the moment it is spawned; `sync_game_cameras` then keeps
//! its `Transform` and `Projection` equal to the description whenever the description changes.
//!
//! Commands (the camera is found by its unique `Name`): `camera.set_position <name> <x> <y> <z>`,
//! `camera.look_at <name> <x> <y> <z>` (sets the target), `camera.set_fov <name> <degrees>`,
//! `camera.view_entity <name> <entity> <azimuth_degrees> <elevation_degrees> <distance>
//! <target_height>` (once: looks at the entity's place raised by `target_height` from a point
//! around it; a close-up of a character for a picture; a following camera module moves it again).
//! Each validates the result with `GameCamera::validate` before changing anything. A module that
//! edits `GameCamera` directly into an invalid state fails the running script from
//! `sync_game_cameras`.

use bevy::prelude::*;
use bevy::transform::TransformSystems;
use retreat_engine_api::{
    AppCommandExt, CameraProjection, CommandArgs, CommandError, CommandOutcome, CommandResult,
    GameCamera,
};

use crate::command_script::fail_running_script;
use crate::entity_names::find_unique_entity_by_name;

/// Adds the camera mapping and the `camera.*` commands.
pub struct GameCameraPlugin;

impl Plugin for GameCameraPlugin {
    fn build(&self, app: &mut App) {
        app.register_command(
            "camera.set_position",
            "camera.set_position <name> <x> <y> <z>",
            set_position_command,
        )
        .register_command(
            "camera.look_at",
            "camera.look_at <name> <x> <y> <z>",
            look_at_command,
        )
        .register_command(
            "camera.view_entity",
            "camera.view_entity <name> <entity> <azimuth_degrees> <elevation_degrees> <distance> <target_height>",
            view_entity_command,
        )
        .register_command(
            "camera.set_fov",
            "camera.set_fov <name> <degrees>",
            set_fov_command,
        )
        // In `PostUpdate`, so it runs after every `Update` system that moves a camera (a follow
        // camera placed from `DrawnPose`), and before transform propagation, so the new pose is
        // drawn in the same frame as what it follows. In `Update` it could run first, showing the
        // camera one frame late: the followed character then trembles when frame times vary.
        .add_systems(
            PostUpdate,
            sync_game_cameras.before(TransformSystems::Propagate),
        );
    }
}

/// Copies every changed `GameCamera` into its `Transform` and `Projection`. This is the one
/// place that knows how the contract's camera becomes Bevy's.
fn sync_game_cameras(
    mut commands: Commands,
    mut cameras: Query<(&Name, &GameCamera, &mut Transform, &mut Projection), Changed<GameCamera>>,
) {
    for (name, camera, mut transform, mut projection) in &mut cameras {
        if let Err(message) = camera.validate() {
            let message = format!("game camera `{name}`: {message}");
            error!("{message}");
            commands.queue(move |world: &mut World| fail_running_script(world, message));
            continue;
        }
        *transform =
            Transform::from_translation(camera.position).looking_at(camera.target, camera.up);
        // The one place a `CameraProjection` becomes Bevy's `Projection`: add a new mode here.
        match camera.projection {
            CameraProjection::Perspective { fov_degrees } => {
                let fov = fov_degrees.to_radians();
                match projection.as_mut() {
                    Projection::Perspective(perspective) => perspective.fov = fov,
                    other => {
                        *other = Projection::Perspective(PerspectiveProjection { fov, ..default() })
                    }
                }
            }
        }
    }
}

/// The `GameCamera` of the entity named by argument 0, as a mutable reference, plus its name.
fn camera_named_by_first_argument<'w>(
    world: &'w mut World,
    args: &CommandArgs,
) -> Result<(String, Mut<'w, GameCamera>), CommandError> {
    let name: String = args.parse(0, "name")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    match world.get_mut::<GameCamera>(entity) {
        Some(camera) => Ok((name, camera)),
        None => Err(args.failure(format!(
            "entity `{name}` is not a game camera (it has no GameCamera component)"
        ))),
    }
}

/// Applies `change` to a copy of the camera, validates the copy, and only then stores it, so a
/// rejected command leaves the camera as it was.
fn change_camera(
    world: &mut World,
    args: &CommandArgs,
    change: impl FnOnce(&mut GameCamera),
) -> CommandResult {
    let (_, mut camera) = camera_named_by_first_argument(world, args)?;
    let mut changed = camera.clone();
    change(&mut changed);
    changed
        .validate()
        .map_err(|message| args.failure(message))?;
    *camera = changed;
    Ok(CommandOutcome::Continue)
}

fn parse_vec3(args: &CommandArgs, first_index: usize) -> Result<Vec3, CommandError> {
    Ok(Vec3::new(
        args.parse(first_index, "x")?,
        args.parse(first_index + 1, "y")?,
        args.parse(first_index + 2, "z")?,
    ))
}

/// `camera.set_position <name> <x> <y> <z>`: moves the camera; it keeps looking at its target.
fn set_position_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let position = parse_vec3(args, 1)?;
    change_camera(world, args, |camera| camera.position = position)
}

/// `camera.look_at <name> <x> <y> <z>`: sets the point the camera looks at.
fn look_at_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let target = parse_vec3(args, 1)?;
    change_camera(world, args, |camera| camera.target = target)
}

/// Where a camera stands that looks at `target` from `distance` away, at `azimuth_degrees` around
/// the up axis (0: on the +Z side, 90: on the +X side) and `elevation_degrees` above the horizon.
/// Pure.
pub fn orbit_position(
    target: Vec3,
    azimuth_degrees: f32,
    elevation_degrees: f32,
    distance: f32,
) -> Vec3 {
    let (azimuth, elevation) = (azimuth_degrees.to_radians(), elevation_degrees.to_radians());
    let (sin_a, cos_a) = bevy::math::ops::sin_cos(azimuth);
    let (sin_e, cos_e) = bevy::math::ops::sin_cos(elevation);
    target + Vec3::new(sin_a * cos_e, sin_e, cos_a * cos_e) * distance
}

/// `camera.view_entity <name> <entity> <azimuth_degrees> <elevation_degrees> <distance>
/// <target_height>`: places the camera once around the entity (see [`orbit_position`]).
fn view_entity_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(6)?;
    let entity_name: String = args.parse(1, "entity")?;
    let azimuth: f32 = args.parse(2, "azimuth_degrees")?;
    let elevation: f32 = args.parse(3, "elevation_degrees")?;
    let distance: f32 = args.parse(4, "distance")?;
    let height: f32 = args.parse(5, "target_height")?;
    if !(azimuth.is_finite() && elevation.is_finite() && height.is_finite())
        || !(distance.is_finite() && distance > 0.0)
    {
        return Err(args.failure("the angles and height must be finite and the distance positive"));
    }
    let entity = find_unique_entity_by_name(world, args, &entity_name)?;
    let Some(place) = world.get::<Transform>(entity).map(|t| t.translation) else {
        return Err(args.failure(format!("`{entity_name}` has no place (no Transform)")));
    };
    let target = place + Vec3::Y * height;
    let position = orbit_position(target, azimuth, elevation, distance);
    change_camera(world, args, |camera| {
        camera.position = position;
        camera.target = target;
    })
}

/// `camera.set_fov <name> <degrees>`: sets the vertical field of view.
fn set_fov_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let degrees: f32 = args.parse(1, "degrees")?;
    change_camera(world, args, |camera| {
        camera.projection = CameraProjection::Perspective {
            fov_degrees: degrees,
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_orbit_stands_around_the_target_at_its_distance() {
        let target = Vec3::new(1.0, 2.0, 3.0);
        let front = orbit_position(target, 0.0, 0.0, 2.0);
        assert!(front.distance(Vec3::new(1.0, 2.0, 5.0)) < 1e-5, "{front}");
        let side = orbit_position(target, 90.0, 0.0, 2.0);
        assert!(side.distance(Vec3::new(3.0, 2.0, 3.0)) < 1e-5, "{side}");
        let above = orbit_position(target, 0.0, 90.0, 2.0);
        assert!(above.distance(Vec3::new(1.0, 4.0, 3.0)) < 1e-5, "{above}");
        assert!((orbit_position(target, 37.0, 21.0, 4.5).distance(target) - 4.5).abs() < 1e-4);
    }

    fn follow(mut cameras: Query<&mut GameCamera>) {
        for mut camera in &mut cameras {
            camera.position.x += 1.0;
        }
    }

    #[test]
    fn a_camera_moved_in_update_is_drawn_there_in_the_same_frame() {
        let mut app = App::new();
        app.add_plugins((MinimalPlugins, TransformPlugin, GameCameraPlugin))
            .add_systems(Update, follow);
        let camera = app
            .world_mut()
            .spawn((
                Name::new("camera"),
                GameCamera::looking_at(Vec3::new(0.0, 2.0, 5.0), Vec3::ZERO),
            ))
            .id();
        for frame in 1..4 {
            app.update();
            let wanted = app
                .world()
                .get::<GameCamera>(camera)
                .expect("camera")
                .position;
            let drawn = app.world().get::<GlobalTransform>(camera).expect("drawn");
            assert_eq!(drawn.translation(), wanted, "frame {frame}");
        }
    }
}
