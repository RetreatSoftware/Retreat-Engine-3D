//! Rollback snapshots with many static map pieces (Dungeon-Crawler's mines in all twelve gate
//! slots: about 1500 fixed boxes and 40 moving bodies).
//!
//! - What a snapshot copies must not grow with the fixed boxes: the copied body and collider
//!   counts are checked exactly, and the capture time with 1500 fixed boxes is printed next to the
//!   time with none (`cargo test physics_snapshot_cost -- --nocapture`).
//! - A rewind and replay of bodies sliding against fixed walls ends bit-for-bit where a run without
//!   a rewind ends (the regression test for copying only moving bodies).

use std::time::{Duration, Instant};

use bevy::prelude::*;
use retreat_engine::{
    CommandScript, PhysicsPlugin, PhysicsSnapshot, RetreatCommandsPlugin, StateHashPlugin,
    capture_physics, compute_state_hash, restore_physics, restore_physics_keeping_broad_phase,
};
use retreat_engine_api::{
    PhysicsBody, PhysicsBodyKind, PhysicsShape, PhysicsVelocity, PhysicsVelocitySet,
};

/// Fixed boxes of the measurement (the mines in all twelve gate slots).
const FIXED_BOXES: u32 = 1500;
/// Moving bodies of the measurement.
const MOVING_BODIES: u32 = 40;
/// Wall boxes per wall: 1 m boxes side by side along x, so a sliding body crosses their seams.
const BOXES_PER_WALL: u32 = 40;
/// Walls stand this far apart (metres) along z.
const WALL_SPACING: f32 = 3.0;

fn test_app() -> App {
    let mut app = App::new();
    app.add_plugins((MinimalPlugins, TransformPlugin, AssetPlugin::default()))
        .init_asset::<Mesh>()
        .init_asset::<StandardMaterial>()
        .add_plugins(RetreatCommandsPlugin {
            seed: 0,
            // A script switches the clock to exactly one fixed tick per update.
            command_script: Some(CommandScript::from_text(
                "snapshot_cost.cmds",
                "wait 100000
",
            )),
        })
        .add_plugins((PhysicsPlugin, StateHashPlugin));
    app.finish();
    app.cleanup();
    app
}

fn fixed_box(world: &mut World, name: String, center: Vec3, half_extents: Vec3) {
    world.spawn((
        Name::new(name),
        PhysicsBody {
            kind: PhysicsBodyKind::Fixed,
            shape: PhysicsShape::Cuboid { half_extents },
            shape_offset: Vec3::ZERO,
        },
        Transform::from_translation(center),
    ));
}

/// How many walls hold `boxes` wall boxes (at least one, so movers always have a wall line).
fn wall_count(boxes: u32) -> u32 {
    boxes.div_ceil(BOXES_PER_WALL).max(1)
}

/// The z of wall `wall`'s centre line.
fn wall_z(wall: u32) -> f32 {
    wall as f32 * WALL_SPACING
}

/// A ground plate plus `boxes` fixed 1 m wall boxes in walls along x (`boxes` may be 0).
fn build_map(world: &mut World, boxes: u32) {
    let walls = wall_count(boxes);
    let depth = walls as f32 * WALL_SPACING;
    fixed_box(
        world,
        "ground".to_string(),
        Vec3::new(0.0, -0.5, depth / 2.0),
        Vec3::new(40.0, 0.5, depth / 2.0 + 6.0),
    );
    for index in 0..boxes {
        let (along, wall) = (index % BOXES_PER_WALL, index / BOXES_PER_WALL);
        fixed_box(
            world,
            format!("wall_{index:05}"),
            Vec3::new(
                along as f32 - BOXES_PER_WALL as f32 / 2.0,
                0.5,
                wall_z(wall),
            ),
            Vec3::splat(0.5),
        );
    }
}

/// `count` characters standing in front of the walls (spread over the walls, then along x).
fn spawn_movers(world: &mut World, count: u32, boxes: u32) {
    let walls = wall_count(boxes);
    for index in 0..count {
        let (wall, slot) = (index % walls, index / walls);
        let center = Vec3::new(-16.0 + slot as f32 * 4.0, 0.7, wall_z(wall) - 1.2);
        world.spawn((
            Name::new(format!("mover_{index:03}")),
            PhysicsBody::character(0.4, 0.3),
            Transform::from_translation(center),
        ));
    }
}

/// The input of tick `tick`: every mover is pushed diagonally into the wall ahead (+z), so it
/// slides along it (+x), at a speed that changes every 40 ticks (a function of the tick only, so a
/// replay gets the same inputs).
fn push_movers(world: &mut World, tick: u32) {
    let speed = if (tick / 40).is_multiple_of(2) {
        1.6
    } else {
        0.9
    };
    let velocity = Vec3::new(speed, 0.0, 0.8);
    let mut query = world.query::<(Entity, &Name, &PhysicsBody)>();
    let movers: Vec<Entity> = query
        .iter(world)
        .filter(|(_, name, _)| name.as_str().starts_with("mover_"))
        .map(|(entity, ..)| entity)
        .collect();
    for mover in movers {
        world.entity_mut(mover).insert(PhysicsVelocitySet(velocity));
    }
}

/// One tick with its input.
fn tick(app: &mut App, tick: u32) {
    push_movers(app.world_mut(), tick);
    app.update();
}

fn scene(boxes: u32, movers: u32) -> App {
    let mut app = test_app();
    build_map(app.world_mut(), boxes);
    spawn_movers(app.world_mut(), movers, boxes);
    app
}

fn hash(app: &mut App) -> u64 {
    compute_state_hash(app.world_mut())
        .expect("every body is named")
        .0
}

/// Pose and velocity of every mover, bit for bit (`to_bits`, so -0.0 and 0.0 differ).
fn mover_bits(app: &mut App) -> Vec<(String, [u32; 13])> {
    let mut query = app
        .world_mut()
        .query::<(&Name, &Transform, &PhysicsVelocity)>();
    let mut found: Vec<(String, [u32; 13])> = query
        .iter(app.world())
        .filter(|(name, ..)| name.as_str().starts_with("mover_"))
        .map(|(name, transform, velocity)| {
            let values = [
                transform.translation.x,
                transform.translation.y,
                transform.translation.z,
                transform.rotation.x,
                transform.rotation.y,
                transform.rotation.z,
                transform.rotation.w,
                velocity.linear.x,
                velocity.linear.y,
                velocity.linear.z,
                velocity.angular.x,
                velocity.angular.y,
                velocity.angular.z,
            ];
            (name.as_str().to_string(), values.map(f32::to_bits))
        })
        .collect();
    found.sort_by(|left, right| left.0.cmp(&right.0));
    found
}

/// The median capture time over `samples` ticks of a running scene.
fn median_capture_time(boxes: u32, movers: u32, samples: u32) -> Duration {
    let mut app = scene(boxes, movers);
    for number in 0..30 {
        tick(&mut app, number);
    }
    let mut times: Vec<Duration> = Vec::new();
    for number in 30..30 + samples {
        tick(&mut app, number);
        let start = Instant::now();
        let snapshot = capture_physics(app.world_mut()).expect("capture");
        times.push(start.elapsed());
        drop(snapshot);
    }
    times.sort();
    times[times.len() / 2]
}

#[test]
fn a_snapshot_copies_only_the_moving_bodies() {
    let mut app = scene(FIXED_BOXES, MOVING_BODIES);
    for number in 0..5 {
        tick(&mut app, number);
    }
    let snapshot = capture_physics(app.world_mut()).expect("capture");
    assert_eq!(snapshot.copied_body_count(), MOVING_BODIES as usize);
    assert_eq!(snapshot.copied_collider_count(), MOVING_BODIES as usize);
}

#[test]
fn snapshot_capture_time_with_and_without_fixed_boxes() {
    let without = median_capture_time(0, MOVING_BODIES, 200);
    let with = median_capture_time(FIXED_BOXES, MOVING_BODIES, 200);
    println!(
        "physics snapshot capture, {MOVING_BODIES} moving bodies (median of 200): \
         no fixed boxes {without:?}, {FIXED_BOXES} fixed boxes {with:?}"
    );
}

/// Captures every tick, like a predicting client.
struct History {
    snapshots: Vec<(u32, PhysicsSnapshot)>,
}

impl History {
    fn snapshot_at(&self, wanted: u32) -> &PhysicsSnapshot {
        &self
            .snapshots
            .iter()
            .find(|(tick, _)| *tick == wanted)
            .expect("a snapshot of that tick")
            .1
    }
}

/// Runs `ticks` ticks; with `rewind = Some((at, to))`, after tick `at` it restores the snapshot of
/// tick `to` and replays ticks `to + 1 ..= at` with the same inputs before going on.
fn run_with_optional_rewind(
    boxes: u32,
    movers: u32,
    ticks: u32,
    rewind: Option<(u32, u32)>,
) -> (u64, Vec<(String, [u32; 13])>) {
    run_with_rewind_by(boxes, movers, ticks, rewind, restore_physics)
}

type Restore = fn(&mut World, &PhysicsSnapshot) -> Result<(), retreat_engine::RollbackError>;

fn run_with_rewind_by(
    boxes: u32,
    movers: u32,
    ticks: u32,
    rewind: Option<(u32, u32)>,
    restore: Restore,
) -> (u64, Vec<(String, [u32; 13])>) {
    let mut app = scene(boxes, movers);
    let mut history = History {
        snapshots: Vec::new(),
    };
    for number in 1..=ticks {
        tick(&mut app, number);
        history
            .snapshots
            .push((number, capture_physics(app.world_mut()).expect("capture")));
        if let Some((at, to)) = rewind
            && number == at
        {
            let before = hash(&mut app);
            restore(app.world_mut(), history.snapshot_at(to)).expect("restore");
            assert_ne!(
                hash(&mut app),
                before,
                "the bodies moved since tick {to}, or the rewind proves nothing"
            );
            for replayed in to + 1..=at {
                tick(&mut app, replayed);
            }
        }
    }
    (hash(&mut app), mover_bits(&mut app))
}

#[test]
fn a_rewind_and_replay_of_bodies_sliding_along_fixed_walls_ends_where_a_run_without_one_ends() {
    let boxes = 3 * BOXES_PER_WALL;
    let movers = 12;
    let (plain_hash, plain_movers) = run_with_optional_rewind(boxes, movers, 140, None);
    let (rewound_hash, rewound_movers) =
        run_with_optional_rewind(boxes, movers, 140, Some((90, 55)));
    assert_eq!(
        rewound_movers, plain_movers,
        "poses and velocities after the replay differ from the run without a rewind"
    );
    assert_eq!(rewound_hash, plain_hash);
    // The movers really slide along the walls: pressed against a wall face (no motion into it)
    // while moving along it.
    for (name, bits) in &plain_movers {
        let velocity_x = f32::from_bits(bits[7]);
        let velocity_z = f32::from_bits(bits[9]);
        assert!(
            velocity_x > 0.5 && velocity_z.abs() < 0.05,
            "{name} is not sliding along a wall: velocity x {velocity_x}, z {velocity_z}"
        );
    }
}

#[test]
fn rewinding_twice_with_many_fixed_boxes_replays_the_same_state() {
    let (plain_hash, plain_movers) = run_with_optional_rewind(FIXED_BOXES, 24, 120, None);
    let (rewound_hash, rewound_movers) =
        run_with_optional_rewind(FIXED_BOXES, 24, 120, Some((100, 70)));
    assert_eq!(rewound_movers, plain_movers);
    assert_eq!(rewound_hash, plain_hash);
}

/// Why every snapshot still copies Rapier's broad phase (which holds every fixed box): its tree,
/// its fattened boxes and its pair list depend on the whole history, and the order it reports new
/// contact pairs in decides the solver's order. A rewind that keeps the present broad phase and
/// restores everything else replays to a different state (or loses contacts the present one already
/// reported), so leaving it out is not correct.
#[test]
fn a_rewind_without_the_captured_broad_phase_does_not_replay_exactly() {
    let boxes = 3 * BOXES_PER_WALL;
    let (plain_hash, plain_movers) = run_with_optional_rewind(boxes, 12, 140, None);
    let (kept_hash, kept_movers) = run_with_rewind_by(
        boxes,
        12,
        140,
        Some((90, 55)),
        restore_physics_keeping_broad_phase,
    );
    assert!(
        kept_hash != plain_hash || kept_movers != plain_movers,
        "the replay matched without the captured broad phase: it may not be part of the state"
    );
}
