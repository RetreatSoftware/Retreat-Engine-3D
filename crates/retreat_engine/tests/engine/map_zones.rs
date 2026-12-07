//! Map zones (scaling plan S1, contract `retreat_engine_api/src/map_zones.rs`): pieces of an
//! inactive zone are out of physics, casts and drawing; they are back in the tick their zone turns
//! on; a rewind across a switch replays bit for bit; a game's own `Visibility` is never touched.
//! `cargo test map_zones -- --nocapture` also prints the snapshot capture time with every zone and
//! with one zone of twelve.

use std::collections::BTreeSet;
use std::time::{Duration, Instant};

use bevy::camera::visibility::VisibilityPlugin;
use bevy::prelude::*;
use retreat_engine::{
    CommandScript, HiddenByMapZone, OutOfPhysics, PhysicsPlugin, PhysicsSnapshot,
    RetreatCommandsPlugin, StateHashPlugin, capture_physics, compute_state_hash, restore_physics,
};
use retreat_engine_api::{
    ActiveMapZones, MapZone, PhysicsBody, PhysicsBodyKind, PhysicsShape, PhysicsTeleport,
    PhysicsVelocity, PhysicsVelocitySet, RayCast, cast_ray,
};

fn test_app() -> App {
    let mut app = App::new();
    app.add_plugins((MinimalPlugins, TransformPlugin, AssetPlugin::default()))
        .init_asset::<Mesh>()
        .init_asset::<StandardMaterial>()
        .init_asset::<bevy::mesh::skinning::SkinnedMeshInverseBindposes>()
        .add_plugins(VisibilityPlugin)
        .add_plugins(RetreatCommandsPlugin {
            seed: 0,
            // A script switches the clock to exactly one fixed tick per update.
            command_script: Some(CommandScript::from_text("map_zones.cmds", "wait 100000\n")),
        })
        .add_plugins((PhysicsPlugin, StateHashPlugin));
    app.finish();
    app.cleanup();
    app
}

fn fixed_box(world: &mut World, name: &str, center: Vec3, half_extents: Vec3, zone: Option<&str>) {
    let mut entity = world.spawn((
        Name::new(name.to_string()),
        PhysicsBody {
            kind: PhysicsBodyKind::Fixed,
            shape: PhysicsShape::Cuboid { half_extents },
            shape_offset: Vec3::ZERO,
        },
        Transform::from_translation(center),
        Visibility::Inherited,
    ));
    if let Some(zone) = zone {
        entity.insert(MapZone(zone.to_string()));
    }
}

fn set_zones(app: &mut App, zones: &[&str]) {
    *app.world_mut().resource_mut::<ActiveMapZones>() = ActiveMapZones::only(zones.iter().copied());
}

fn named(app: &mut App, name: &str) -> Entity {
    let world = app.world_mut();
    let mut query = world.query::<(Entity, &Name)>();
    query
        .iter(world)
        .find(|(_, found)| found.as_str() == name)
        .map(|(entity, _)| entity)
        .unwrap_or_else(|| panic!("no entity named {name}"))
}

/// Does a ray straight down from 5 m above `(x, z)` hit something?
fn ray_down_hits(app: &mut App, x: f32) -> Option<String> {
    cast_ray(
        app.world_mut(),
        &RayCast {
            origin: Vec3::new(x, 5.0, 0.0),
            direction: Vec3::NEG_Y,
            max_distance: 20.0,
            exclude: Vec::new(),
        },
    )
    .map(|hit| hit.name)
}

/// Two floors: zone `a` at x 0, zone `b` at x 100.
fn two_floors() -> App {
    let mut app = test_app();
    let world = app.world_mut();
    fixed_box(
        world,
        "floor_a",
        Vec3::new(0.0, -0.5, 0.0),
        Vec3::new(10.0, 0.5, 10.0),
        Some("a"),
    );
    fixed_box(
        world,
        "floor_b",
        Vec3::new(100.0, -0.5, 0.0),
        Vec3::new(10.0, 0.5, 10.0),
        Some("b"),
    );
    app.update();
    app.update();
    app
}

#[test]
fn a_piece_of_an_inactive_zone_is_out_of_physics_casts_and_drawing_and_comes_back() {
    let mut app = two_floors();
    assert_eq!(ray_down_hits(&mut app, 100.0).as_deref(), Some("floor_b"));
    set_zones(&mut app, &["a"]);
    app.update();
    let floor_b = named(&mut app, "floor_b");
    assert!(app.world().entity(floor_b).contains::<OutOfPhysics>());
    assert!(app.world().entity(floor_b).contains::<HiddenByMapZone>());
    assert_eq!(
        ray_down_hits(&mut app, 100.0),
        None,
        "a cast hit a piece of an inactive zone"
    );
    assert_eq!(ray_down_hits(&mut app, 0.0).as_deref(), Some("floor_a"));
    assert_eq!(
        app.world().get::<InheritedVisibility>(floor_b),
        Some(&InheritedVisibility::HIDDEN)
    );
    set_zones(&mut app, &["b"]);
    app.update();
    let floor_a = named(&mut app, "floor_a");
    assert!(!app.world().entity(floor_b).contains::<OutOfPhysics>());
    assert!(app.world().entity(floor_a).contains::<OutOfPhysics>());
    assert_eq!(ray_down_hits(&mut app, 100.0).as_deref(), Some("floor_b"));
    assert_eq!(ray_down_hits(&mut app, 0.0), None);
    assert_eq!(
        app.world().get::<InheritedVisibility>(floor_b),
        Some(&InheritedVisibility::VISIBLE)
    );
}

#[test]
fn every_zone_is_active_by_default_and_untagged_pieces_are_never_touched() {
    let mut app = test_app();
    fixed_box(
        app.world_mut(),
        "ground",
        Vec3::new(0.0, -0.5, 0.0),
        Vec3::new(5.0, 0.5, 5.0),
        None,
    );
    app.update();
    app.update();
    assert_eq!(
        *app.world().resource::<ActiveMapZones>(),
        ActiveMapZones::All
    );
    set_zones(&mut app, &[]);
    app.update();
    let ground = named(&mut app, "ground");
    assert!(!app.world().entity(ground).contains::<OutOfPhysics>());
    assert_eq!(ray_down_hits(&mut app, 0.0).as_deref(), Some("ground"));
}

#[test]
fn a_ball_teleported_into_a_zone_turned_on_in_the_same_tick_rests_on_its_floor() {
    let mut app = two_floors();
    set_zones(&mut app, &["a"]);
    app.world_mut().spawn((
        Name::new("ball"),
        PhysicsBody {
            kind: PhysicsBodyKind::Dynamic,
            shape: PhysicsShape::Ball { radius: 0.5 },
            shape_offset: Vec3::ZERO,
        },
        Transform::from_xyz(0.0, 0.5, 0.0),
    ));
    for _ in 0..30 {
        app.update();
    }
    let ball = named(&mut app, "ball");
    // The arrival: the zone turns on and the ball is teleported there in the same tick.
    set_zones(&mut app, &["b"]);
    app.world_mut()
        .entity_mut(ball)
        .insert(PhysicsTeleport(Vec3::new(100.0, 0.5, 0.0)));
    let mut lowest = f32::MAX;
    for _ in 0..120 {
        app.update();
        lowest = lowest.min(app.world().get::<Transform>(ball).unwrap().translation.y);
    }
    let resting = app.world().get::<Transform>(ball).unwrap().translation;
    assert!(
        (resting.x - 100.0).abs() < 0.01 && (resting.y - 0.5).abs() < 0.02,
        "the ball did not rest on zone b's floor: {resting}"
    );
    assert!(
        lowest > 0.45,
        "the ball sank to {lowest} before the floor held it"
    );
}

#[test]
fn turning_a_zone_off_while_a_ball_rests_on_it_drops_the_ball() {
    // The other side of the rule: a piece is really gone while its zone is off.
    let mut app = two_floors();
    app.world_mut().spawn((
        Name::new("ball"),
        PhysicsBody {
            kind: PhysicsBodyKind::Dynamic,
            shape: PhysicsShape::Ball { radius: 0.5 },
            shape_offset: Vec3::ZERO,
        },
        Transform::from_xyz(100.0, 0.5, 0.0),
    ));
    for _ in 0..30 {
        app.update();
    }
    set_zones(&mut app, &["a"]);
    for _ in 0..60 {
        app.update();
    }
    let ball = named(&mut app, "ball");
    let y = app.world().get::<Transform>(ball).unwrap().translation.y;
    assert!(
        y < -1.0,
        "the ball still rests on a floor whose zone is off: y {y}"
    );
}

#[test]
fn the_engine_never_writes_a_tagged_entitys_own_visibility() {
    let mut app = two_floors();
    let floor_b = named(&mut app, "floor_b");
    let child = app
        .world_mut()
        .spawn((Name::new("floor_b_art"), Visibility::Inherited))
        .id();
    app.world_mut().entity_mut(floor_b).add_child(child);
    // The game hides the piece itself (a prefab drawn over it).
    app.world_mut()
        .entity_mut(floor_b)
        .insert(Visibility::Hidden);
    app.update();
    set_zones(&mut app, &["a"]);
    app.update();
    assert_eq!(
        app.world().get::<Visibility>(floor_b),
        Some(&Visibility::Hidden)
    );
    assert_eq!(
        app.world().get::<InheritedVisibility>(child),
        Some(&InheritedVisibility::HIDDEN)
    );
    // The game shows it again while its zone is off: still not drawn.
    app.world_mut()
        .entity_mut(floor_b)
        .insert(Visibility::Inherited);
    app.update();
    assert_eq!(
        app.world().get::<InheritedVisibility>(floor_b),
        Some(&InheritedVisibility::HIDDEN)
    );
    assert_eq!(
        app.world().get::<InheritedVisibility>(child),
        Some(&InheritedVisibility::HIDDEN)
    );
    // The game hides it again, then the zone comes back: hidden by the game, shown by nobody.
    app.world_mut()
        .entity_mut(floor_b)
        .insert(Visibility::Hidden);
    app.update();
    set_zones(&mut app, &["a", "b"]);
    app.update();
    assert_eq!(
        app.world().get::<Visibility>(floor_b),
        Some(&Visibility::Hidden)
    );
    assert_eq!(
        app.world().get::<InheritedVisibility>(floor_b),
        Some(&InheritedVisibility::HIDDEN)
    );
    app.world_mut()
        .entity_mut(floor_b)
        .insert(Visibility::Inherited);
    app.update();
    assert_eq!(
        app.world().get::<InheritedVisibility>(child),
        Some(&InheritedVisibility::VISIBLE)
    );
}

// --- Rollback across a zone switch -------------------------------------------------------------

/// Wall boxes per wall: 1 m boxes side by side along x.
const BOXES_PER_WALL: u32 = 30;
/// Walls stand this far apart along z.
const WALL_SPACING: f32 = 3.0;
const WALLS: u32 = 4;

/// Wall `wall`'s zone.
fn wall_zone(wall: u32) -> String {
    format!("wall_{wall}")
}

/// A ground plate (no zone) and `WALLS` walls, each its own zone, plus movers pressed into them.
fn wall_scene() -> App {
    let mut app = test_app();
    let world = app.world_mut();
    let depth = WALLS as f32 * WALL_SPACING;
    fixed_box(
        world,
        "ground",
        Vec3::new(0.0, -0.5, depth / 2.0),
        Vec3::new(40.0, 0.5, depth / 2.0 + 6.0),
        None,
    );
    for wall in 0..WALLS {
        for along in 0..BOXES_PER_WALL {
            fixed_box(
                world,
                &format!("wall_{wall}_{along:03}"),
                Vec3::new(
                    along as f32 - BOXES_PER_WALL as f32 / 2.0,
                    0.5,
                    wall as f32 * WALL_SPACING,
                ),
                Vec3::splat(0.5),
                Some(&wall_zone(wall)),
            );
        }
        for slot in 0..3 {
            world.spawn((
                Name::new(format!("mover_{wall}_{slot}")),
                PhysicsBody::character(0.4, 0.3),
                Transform::from_xyz(
                    -12.0 + slot as f32 * 4.0,
                    0.7,
                    wall as f32 * WALL_SPACING - 1.2,
                ),
            ));
        }
    }
    app
}

/// The zones of tick `tick`: wall 1 is off from tick 50 to 69, wall 2 from 60 to 99.
fn zones_at(tick: u32) -> ActiveMapZones {
    let off: BTreeSet<u32> = [(1, 50..70), (2, 60..100)]
        .into_iter()
        .filter(|(_, ticks)| ticks.contains(&tick))
        .map(|(wall, _)| wall)
        .collect();
    ActiveMapZones::only((0..WALLS).filter(|wall| !off.contains(wall)).map(wall_zone))
}

/// One tick with its input: the zones and a push into the wall ahead, sliding along it.
fn wall_tick(app: &mut App, tick: u32) {
    *app.world_mut().resource_mut::<ActiveMapZones>() = zones_at(tick);
    let speed = if (tick / 40).is_multiple_of(2) {
        1.6
    } else {
        0.9
    };
    let world = app.world_mut();
    let mut query = world.query::<(Entity, &Name)>();
    let movers: Vec<Entity> = query
        .iter(world)
        .filter(|(_, name)| name.as_str().starts_with("mover_"))
        .map(|(entity, _)| entity)
        .collect();
    for mover in movers {
        world
            .entity_mut(mover)
            .insert(PhysicsVelocitySet(Vec3::new(speed, 0.0, 0.8)));
    }
    app.update();
}

type MoverBits = Vec<(String, [u32; 6])>;

fn mover_bits(app: &mut App) -> MoverBits {
    let world = app.world_mut();
    let mut query = world.query::<(&Name, &Transform, &PhysicsVelocity)>();
    let mut found: MoverBits = query
        .iter(world)
        .filter(|(name, ..)| name.as_str().starts_with("mover_"))
        .map(|(name, transform, velocity)| {
            let values = [
                transform.translation.x,
                transform.translation.y,
                transform.translation.z,
                velocity.linear.x,
                velocity.linear.y,
                velocity.linear.z,
            ];
            (name.as_str().to_string(), values.map(f32::to_bits))
        })
        .collect();
    found.sort_by(|left, right| left.0.cmp(&right.0));
    found
}

/// Runs 140 ticks, capturing after each like a predicting client; each `(at, to)` restores the
/// snapshot of tick `to` after tick `at` and replays up to `at`.
fn run_walls(rewinds: &[(u32, u32)]) -> (u64, MoverBits) {
    let mut app = wall_scene();
    let mut snapshots: Vec<(u32, PhysicsSnapshot)> = Vec::new();
    for number in 1..=140 {
        wall_tick(&mut app, number);
        snapshots.push((number, capture_physics(app.world_mut()).expect("capture")));
        for (at, to) in rewinds.iter().copied().filter(|(at, _)| *at == number) {
            let snapshot = &snapshots
                .iter()
                .find(|(tick, _)| *tick == to)
                .expect("snapshot")
                .1;
            restore_physics(app.world_mut(), snapshot).expect("restore");
            for replayed in to + 1..=at {
                wall_tick(&mut app, replayed);
            }
        }
    }
    let hash = compute_state_hash(app.world_mut()).expect("named").0;
    (hash, mover_bits(&mut app))
}

#[test]
fn rewinds_across_zone_switches_replay_bit_for_bit() {
    let (plain_hash, plain) = run_walls(&[]);
    // Rewinds that land before a switch off, inside an off window, and before a switch back on.
    for rewinds in [
        vec![(55, 45)],
        vec![(66, 52)],
        vec![(75, 58)],
        vec![(110, 90), (120, 64)],
    ] {
        let (hash, movers) = run_walls(&rewinds);
        assert_eq!(movers, plain, "rewinds {rewinds:?} replayed differently");
        assert_eq!(hash, plain_hash, "rewinds {rewinds:?}");
    }
    // The switches mattered: the same run with every wall always on ends elsewhere.
    let plain_without_switches = {
        let mut app = wall_scene();
        for number in 1..=140 {
            wall_tick_without_zones(&mut app, number);
        }
        mover_bits(&mut app)
    };
    assert_ne!(
        plain, plain_without_switches,
        "switching walls changed nothing: the test proves nothing"
    );
}

fn wall_tick_without_zones(app: &mut App, tick: u32) {
    let speed = if (tick / 40).is_multiple_of(2) {
        1.6
    } else {
        0.9
    };
    let world = app.world_mut();
    let mut query = world.query::<(Entity, &Name)>();
    let movers: Vec<Entity> = query
        .iter(world)
        .filter(|(_, name)| name.as_str().starts_with("mover_"))
        .map(|(entity, _)| entity)
        .collect();
    for mover in movers {
        world
            .entity_mut(mover)
            .insert(PhysicsVelocitySet(Vec3::new(speed, 0.0, 0.8)));
    }
    app.update();
}

// --- What a snapshot costs with one zone of twelve --------------------------------------------

/// The median capture time with 12 zones of 125 boxes and 40 movers on an untagged ground, with
/// `active` zones on.
fn median_capture(active: Option<u32>) -> Duration {
    let mut app = test_app();
    let world = app.world_mut();
    fixed_box(
        world,
        "ground",
        Vec3::new(0.0, -0.5, 0.0),
        Vec3::new(60.0, 0.5, 60.0),
        None,
    );
    for zone in 0..12u32 {
        for index in 0..125u32 {
            let center = Vec3::new(
                -55.0 + (index % 25) as f32 * 2.0,
                0.5,
                -55.0 + zone as f32 * 9.0 + (index / 25) as f32 * 1.5,
            );
            fixed_box(
                world,
                &format!("piece_{zone:02}_{index:03}"),
                center,
                Vec3::splat(0.5),
                Some(&format!("zone_{zone}")),
            );
        }
    }
    for index in 0..40u32 {
        world.spawn((
            Name::new(format!("mover_{index:02}")),
            PhysicsBody::character(0.4, 0.3),
            Transform::from_xyz(-50.0 + index as f32 * 2.5, 0.7, 52.0),
        ));
    }
    if let Some(count) = active {
        *app.world_mut().resource_mut::<ActiveMapZones>() =
            ActiveMapZones::only((0..count).map(|zone| format!("zone_{zone}")));
    }
    for _ in 0..30 {
        app.update();
    }
    let mut times = Vec::new();
    for _ in 0..200 {
        app.update();
        let start = Instant::now();
        let snapshot = capture_physics(app.world_mut()).expect("capture");
        times.push(start.elapsed());
        drop(snapshot);
    }
    times.sort();
    times[times.len() / 2]
}

#[test]
fn snapshot_capture_time_with_every_zone_and_with_one_of_twelve() {
    let every = median_capture(None);
    let one = median_capture(Some(1));
    println!(
        "physics snapshot capture, 1500 zoned boxes, 40 movers (median of 200): every zone {every:?}, \
         one zone of twelve {one:?}"
    );
}
