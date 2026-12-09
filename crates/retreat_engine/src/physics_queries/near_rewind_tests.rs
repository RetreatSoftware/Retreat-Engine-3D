//! The near-only rewind (scaling plan S5) gives exactly the targets and hits of the full rewind
//! (seeded random scenes), and what it saves
//! (`cargo test -p retreat_engine --lib near_rewind -- --nocapture`).
//!
//! A scene is a real physics world (moving bodies of every shape, with and without offsets, some
//! intangible, retired or excluded; fixed walls, one sharing a name with a recorded body) and a
//! random pose history that need not match the present (a client's history is the server's past):
//! random walks, teleports, entities absent for a while, held back, bodyless poses, names without
//! an entity, a shape that changes, a tick recorded again.

use std::collections::{BTreeMap, BTreeSet};
use std::time::{Duration, Instant};

use retreat_engine_api::{
    Intangible, MAX_REWIND_TICKS, PhysicsBody, PhysicsBodyKind, PhysicsShape, RemovePhysicsBody,
    Replicated,
};
use retreat_rng::RetreatRng;

use super::*;
use crate::net::body_state::BodyState;
use crate::net::simulate_tick;
use crate::{PhysicsPlugin, RetreatCommandsPlugin};

fn physics_app() -> App {
    let mut app = App::new();
    app.add_plugins((MinimalPlugins, TransformPlugin, AssetPlugin::default()))
        .init_asset::<Mesh>()
        .init_asset::<StandardMaterial>()
        .add_plugins(RetreatCommandsPlugin::default())
        .add_plugins(PhysicsPlugin);
    app.finish();
    app.cleanup();
    app.update();
    app
}

fn chance(rng: &mut RetreatRng, probability: f32) -> bool {
    rng.next_f32() < probability
}

fn pick<T: Copy>(rng: &mut RetreatRng, items: &[T]) -> T {
    items[(rng.next_u64() % items.len() as u64) as usize]
}

fn shape(rng: &mut RetreatRng) -> PhysicsShape {
    match rng.next_u64() % 3 {
        0 => PhysicsShape::Ball {
            radius: rng.range_f32(0.1, 1.5),
        },
        1 => PhysicsShape::Cuboid {
            half_extents: Vec3::new(
                rng.range_f32(0.1, 2.0),
                rng.range_f32(0.1, 2.0),
                rng.range_f32(0.1, 2.0),
            ),
        },
        _ => PhysicsShape::Capsule {
            half_height: rng.range_f32(0.1, 1.0),
            radius: rng.range_f32(0.1, 0.8),
        },
    }
}

fn description(rng: &mut RetreatRng) -> PhysicsBody {
    PhysicsBody {
        kind: PhysicsBodyKind::Dynamic,
        shape: shape(rng),
        shape_offset: if chance(rng, 0.3) {
            Vec3::new(
                rng.range_f32(-1.0, 1.0),
                rng.range_f32(-1.0, 1.0),
                rng.range_f32(-1.0, 1.0),
            )
        } else {
            Vec3::ZERO
        },
    }
}

fn rotation(rng: &mut RetreatRng) -> Quat {
    Quat::from_euler(
        EulerRot::YXZ,
        rng.range_f32(-3.1, 3.1),
        rng.range_f32(-1.5, 1.5),
        rng.range_f32(-3.1, 3.1),
    )
}

fn point(rng: &mut RetreatRng, half: f32) -> Vec3 {
    Vec3::new(
        rng.range_f32(-half, half),
        rng.range_f32(-2.0, 4.0),
        rng.range_f32(-half, half),
    )
}

/// One recorded entity's walk through the history.
struct Walker {
    name: String,
    description: PhysicsBody,
    bodyless: bool,
    translation: Vec3,
    rotation: Quat,
    velocity: Vec3,
}

struct Scene {
    app: App,
    entities: Vec<Entity>,
    first_tick: u64,
    last_tick: u64,
    half: f32,
}

/// A world of `bodies` moving bodies and a few walls, and a history of `ticks` ticks.
fn scene(rng: &mut RetreatRng, bodies: usize, ticks: u64, half: f32) -> Scene {
    let mut app = physics_app();
    let world = app.world_mut();
    let mut walkers = Vec::new();
    let mut entities = Vec::new();
    for index in 0..bodies {
        let name = format!("body_{index:04}");
        let walker = Walker {
            name: name.clone(),
            description: description(rng),
            bodyless: chance(rng, 0.05),
            translation: point(rng, half),
            rotation: rotation(rng),
            velocity: Vec3::new(rng.range_f32(-0.3, 0.3), 0.0, rng.range_f32(-0.3, 0.3)),
        };
        // Most recorded names have an entity now; some were never here (or are gone).
        if chance(rng, 0.9) {
            let entity = world
                .spawn((
                    Name::new(name),
                    walker.description.clone(),
                    Transform::from_translation(point(rng, half)),
                ))
                .id();
            entities.push(entity);
        }
        walkers.push(walker);
    }
    for index in 0..(bodies / 10).max(2) {
        world.spawn((
            Name::new(format!("wall_{index:03}")),
            PhysicsBody {
                kind: PhysicsBodyKind::Fixed,
                shape: shape(rng),
                shape_offset: Vec3::ZERO,
            },
            Transform::from_translation(point(rng, half)),
        ));
    }
    // A fixed body named like a recorded one: the past body wins while the history holds it.
    world.spawn((
        Name::new("body_0000_wall"),
        PhysicsBody {
            kind: PhysicsBodyKind::Fixed,
            ..PhysicsBody::dynamic_cube(1.0)
        },
        Transform::from_translation(point(rng, half)),
    ));
    walkers.push(Walker {
        name: "body_0000_wall".to_string(),
        description: PhysicsBody::dynamic_cube(1.0),
        bodyless: false,
        translation: point(rng, half),
        rotation: Quat::IDENTITY,
        velocity: Vec3::ZERO,
    });
    simulate_tick(app.world_mut());
    // Some bodies are retired (removed since; still hittable in the past) or intangible now.
    for entity in &entities {
        if chance(rng, 0.05) {
            app.world_mut()
                .entity_mut(*entity)
                .insert(RemovePhysicsBody);
        } else if chance(rng, 0.05) {
            app.world_mut().entity_mut(*entity).insert(Intangible);
        }
    }
    simulate_tick(app.world_mut());

    let first_tick = 1000 + rng.next_u64() % 1000;
    let mut history = PoseHistory::default();
    let mut tick = first_tick;
    let mut last_tick = first_tick;
    for _ in 0..ticks {
        let mut recorded = Vec::new();
        let mut poses = Vec::new();
        let mut held = BTreeSet::new();
        for walker in &mut walkers {
            walker.translation += walker.velocity;
            walker.rotation = (walker.rotation * Quat::from_rotation_y(0.05)).normalize();
            if chance(rng, 0.003) {
                // A teleport (respawn, travel).
                walker.translation = point(rng, half);
            }
            if chance(rng, 0.01) {
                walker.velocity =
                    Vec3::new(rng.range_f32(-2.0, 2.0), 0.0, rng.range_f32(-2.0, 2.0));
            }
            if chance(rng, 0.003) {
                walker.description = description(rng);
            }
            if chance(rng, 0.05) {
                continue; // absent at this tick
            }
            if chance(rng, 0.05) {
                held.insert(walker.name.clone());
            }
            if walker.bodyless {
                poses.push((
                    walker.name.clone(),
                    retreat_engine_api::NetPose {
                        translation: walker.translation,
                        rotation: walker.rotation,
                    },
                ));
            } else {
                recorded.push(BodyState {
                    name: walker.name.clone(),
                    description: walker.description.clone(),
                    translation: walker.translation,
                    rotation: walker.rotation,
                    linear_velocity: Vec3::ZERO,
                    angular_velocity: Vec3::ZERO,
                    sleeping: false,
                    synced: Replicated::full().kinds.into_iter().collect(),
                });
            }
        }
        // Sometimes a tick is recorded again (rebuilds the near-only bookkeeping).
        let again = chance(rng, 0.02);
        let record_tick = if again { last_tick } else { tick };
        history.record_held(record_tick, &recorded, &poses, MAX_REWIND_TICKS, &held);
        last_tick = record_tick;
        if !again {
            tick += 1 + u64::from(chance(rng, 0.1));
        }
    }
    app.world_mut().insert_resource(history);
    Scene {
        app,
        entities,
        first_tick: first_tick.max(last_tick.saturating_sub(MAX_REWIND_TICKS)),
        last_tick,
        half,
    }
}

fn view_tick(rng: &mut RetreatRng, scene: &Scene) -> f64 {
    let span = (scene.last_tick - scene.first_tick) as f64;
    match rng.next_u64() % 10 {
        0 => pick(rng, &[0.0, -3.0, 1.0]),
        1 => scene.last_tick as f64 + rng.range_f32(0.0, 20.0) as f64,
        2 => scene.first_tick as f64 - rng.range_f32(0.0, 20.0) as f64,
        3 => (scene.first_tick + rng.next_u64() % (span as u64 + 1)) as f64,
        _ => scene.first_tick as f64 + span * f64::from(rng.next_f32()),
    }
}

fn exclude(rng: &mut RetreatRng, scene: &Scene) -> Vec<Entity> {
    let mut exclude = Vec::new();
    if !scene.entities.is_empty() && chance(rng, 0.5) {
        for _ in 0..1 + rng.next_u64() % 3 {
            exclude.push(pick(rng, &scene.entities));
        }
    }
    exclude
}

fn ray(rng: &mut RetreatRng, scene: &Scene) -> RayCast {
    let origin = point(rng, scene.half);
    let towards = point(rng, scene.half);
    RayCast {
        origin,
        direction: towards - origin,
        max_distance: pick(rng, &[2.0, 5.0, 20.0, 80.0, 0.0]),
        exclude: exclude(rng, scene),
    }
}

fn shape_cast(rng: &mut RetreatRng, scene: &Scene) -> ShapeCast {
    let ray = ray(rng, scene);
    ShapeCast {
        shape: shape(rng),
        origin: ray.origin,
        rotation: rotation(rng),
        direction: ray.direction,
        max_distance: ray.max_distance,
        exclude: ray.exclude,
    }
}

/// What two target lists must share: names, entities and the exact pose bits.
fn picture(targets: &[Target]) -> Vec<(String, Entity, [u32; 7])> {
    targets
        .iter()
        .map(|target| {
            let t = target.pose.translation;
            let r = target.pose.rotation;
            let bits = [t.x, t.y, t.z, r.x, r.y, r.z, r.w].map(f32::to_bits);
            (target.name.clone(), target.entity, bits)
        })
        .collect()
}

fn hit_picture(hit: &Option<CastHit>) -> Option<(String, Entity, u32, [u32; 6])> {
    hit.as_ref().map(|hit| {
        let bits = [
            hit.point.x,
            hit.point.y,
            hit.point.z,
            hit.normal.x,
            hit.normal.y,
            hit.normal.z,
        ]
        .map(f32::to_bits);
        (hit.name.clone(), hit.entity, hit.distance.to_bits(), bits)
    })
}

#[test]
fn the_near_only_rewind_casts_exactly_like_the_full_rewind_in_random_scenes() {
    let mut casts = 0;
    let mut hits = 0;
    let mut near_rewound = 0usize;
    let mut full_rewound = 0usize;
    for seed in 0..60 {
        let mut rng = RetreatRng::from_seed(seed);
        let bodies = 5 + (rng.next_u64() % 60) as usize;
        let ticks = 10 + rng.next_u64() % 100;
        let half = pick(&mut rng, &[3.0, 10.0, 40.0]);
        let mut scene = scene(&mut rng, bodies, ticks, half);
        for _ in 0..150 {
            let view = view_tick(&mut rng, &scene);
            if chance(&mut rng, 0.5) {
                let cast = ray(&mut rng, &scene);
                let world = scene.app.world_mut();
                let near_hit = cast_ray_in_past(world, &cast, view);
                let full = ray_box(&cast)
                    .map(|near| targets_at_full_rewind(world, &cast.exclude, view, Some(near)));
                if let (Some(near), Some(full)) = (ray_box(&cast), full.as_ref()) {
                    let near_targets = targets_at(world, &cast.exclude, view, near);
                    assert_eq!(
                        picture(&near_targets),
                        picture(full),
                        "seed {seed} {cast:?} at {view}"
                    );
                }
                let full_hit = full.and_then(|full| closest_ray_hit(full, &cast));
                assert_eq!(
                    hit_picture(&near_hit),
                    hit_picture(&full_hit),
                    "seed {seed} {cast:?} at {view}"
                );
                hits += usize::from(near_hit.is_some());
            } else {
                let cast = shape_cast(&mut rng, &scene);
                let world = scene.app.world_mut();
                let near_hit = cast_shape_in_past(world, &cast, view);
                let full = shape_box(&cast)
                    .map(|near| targets_at_full_rewind(world, &cast.exclude, view, Some(near)));
                if let (Some(near), Some(full)) = (shape_box(&cast), full.as_ref()) {
                    let near_targets = targets_at(world, &cast.exclude, view, near);
                    assert_eq!(
                        picture(&near_targets),
                        picture(full),
                        "seed {seed} {cast:?} at {view}"
                    );
                }
                let full_hit = full.and_then(|full| closest_shape_hit(full, &cast));
                assert_eq!(
                    hit_picture(&near_hit),
                    hit_picture(&full_hit),
                    "seed {seed} {cast:?} at {view}"
                );
                hits += usize::from(near_hit.is_some());
            }
            let history = scene.app.world().resource::<PoseHistory>();
            near_rewound += history.near(view, |_, _| false).len();
            full_rewound += history.at(view).map_or(0, |past| past.len());
            casts += 1;
        }
    }
    println!(
        "near-rewind-property casts={casts} hits={hits} jumpers={near_rewound} full={full_rewound}"
    );
    // The scenes are dense enough that the comparison means something.
    assert!(hits > casts / 5, "{hits} hits in {casts} casts");
    assert!(
        full_rewound > near_rewound,
        "jumps alone are rewound by every cast"
    );
}

/// A crowd walking across a map of twelve 150 m slots (Dungeon-Crawler's shape), the history of
/// a server (every tick, [`MAX_REWIND_TICKS`] deep).
fn crowd(bodies: usize, seed: u64) -> (App, u64) {
    let mut rng = RetreatRng::from_seed(seed);
    let mut app = physics_app();
    let world = app.world_mut();
    let mut walkers = Vec::new();
    for index in 0..bodies {
        let slot = (index % 12) as f32;
        let center = Vec3::new((slot % 4.0) * 150.0, 0.0, (slot / 4.0).floor() * 150.0);
        let start = center + Vec3::new(rng.range_f32(-45.0, 45.0), 1.0, rng.range_f32(-45.0, 45.0));
        let name = format!("walker_{index:05}");
        let body = PhysicsBody::character(0.55, 0.35);
        world.spawn((
            Name::new(name.clone()),
            body.clone(),
            Transform::from_translation(start),
        ));
        let velocity = Vec3::new(rng.range_f32(-1.0, 1.0), 0.0, rng.range_f32(-1.0, 1.0))
            .normalize_or_zero()
            * 5.0
            / 64.0;
        walkers.push((name, body, start, velocity));
    }
    simulate_tick(app.world_mut());
    let mut history = PoseHistory::default();
    let last = 5000;
    for tick in last - MAX_REWIND_TICKS..=last {
        let bodies: Vec<BodyState> = walkers
            .iter()
            .map(|(name, description, start, velocity)| BodyState {
                name: name.clone(),
                description: description.clone(),
                translation: *start + *velocity * tick as f32,
                rotation: Quat::IDENTITY,
                linear_velocity: Vec3::ZERO,
                angular_velocity: Vec3::ZERO,
                sleeping: false,
                synced: Replicated::full().kinds.into_iter().collect(),
            })
            .collect();
        history.record(tick, &bodies, &[], MAX_REWIND_TICKS);
    }
    app.world_mut().insert_resource(history);
    (app, last)
}

/// The measurement of scaling plan S5 (numbers in the engine `CLAUDE.md`, "Lag compensation").
/// Prints the time per lag-compensated cast of the full rewind and of the near-only rewind (a
/// melee ball and a 30 m shot from a walker, at a view about 100 ms back); checks both hit the
/// same; and the time one tick's record costs the server.
#[test]
fn measure_the_near_only_rewind_against_the_full_rewind() {
    for bodies in [650, 2600] {
        let (mut app, last) = crowd(bodies, 3);
        let world = app.world_mut();
        let view = last as f64 - 6.5;
        let names: BTreeMap<String, Entity> = world
            .query::<(&Name, Entity)>()
            .iter(world)
            .map(|(name, entity)| (name.as_str().to_string(), entity))
            .collect();
        // Every attacker is a walker, swinging and shooting from where it was at the view.
        let origins: Vec<(Vec3, Entity)> = {
            let history = world.resource::<PoseHistory>();
            let past = history.at(view).expect("history");
            past.iter()
                .step_by((bodies / 64).max(1))
                .take(64)
                .map(|(name, body)| (body.translation, names[name]))
                .collect()
        };
        let swing = |(origin, attacker): (Vec3, Entity)| ShapeCast {
            shape: PhysicsShape::Ball { radius: 0.4 },
            origin,
            rotation: Quat::IDENTITY,
            direction: Vec3::X,
            max_distance: 2.0,
            exclude: vec![attacker],
        };
        // A shot at a walker of the same slot (the next walker's index is 12 on).
        let targets: Vec<Vec3> = {
            let history = world.resource::<PoseHistory>();
            let past = history.at(view).expect("history");
            let all: Vec<Vec3> = past.values().map(|body| body.translation).collect();
            (0..origins.len())
                .map(|index| all[(index * (bodies / 64).max(1) + 12) % all.len()])
                .collect()
        };
        let aim = |origin: Vec3| {
            let index = origins.iter().position(|(o, _)| *o == origin).unwrap_or(0);
            targets[index] - origin
        };
        let shot = |(origin, attacker): (Vec3, Entity)| RayCast {
            origin,
            direction: aim(origin),
            max_distance: 150.0,
            exclude: vec![attacker],
        };
        let mut full = Duration::MAX;
        let mut near = Duration::MAX;
        let mut full_hits = Vec::new();
        let mut near_hits = Vec::new();
        for _ in 0..3 {
            let start = Instant::now();
            full_hits.clear();
            for origin in &origins {
                let cast = swing(*origin);
                let targets = targets_at_full_rewind(world, &cast.exclude, view, shape_box(&cast));
                full_hits.push(hit_picture(&closest_shape_hit(targets, &cast)));
                let cast = shot(*origin);
                let targets = targets_at_full_rewind(world, &cast.exclude, view, ray_box(&cast));
                full_hits.push(hit_picture(&closest_ray_hit(targets, &cast)));
            }
            full = full.min(start.elapsed());
            let start = Instant::now();
            near_hits.clear();
            for origin in &origins {
                near_hits.push(hit_picture(&cast_shape_in_past(
                    world,
                    &swing(*origin),
                    view,
                )));
                near_hits.push(hit_picture(&cast_ray_in_past(world, &shot(*origin), view)));
            }
            near = near.min(start.elapsed());
        }
        assert_eq!(full_hits, near_hits);
        let casts = (origins.len() * 2) as f64;
        // One server tick's record, anchors included.
        let bodies_now: Vec<BodyState> = {
            let history = world.resource::<PoseHistory>();
            let past = history.at(last as f64).expect("history");
            past.into_iter()
                .map(|(name, body)| BodyState {
                    name,
                    description: body.description.expect("a body"),
                    translation: body.translation + Vec3::X * 0.05,
                    rotation: body.rotation,
                    linear_velocity: Vec3::ZERO,
                    angular_velocity: Vec3::ZERO,
                    sleeping: false,
                    synced: Replicated::full().kinds.into_iter().collect(),
                })
                .collect()
        };
        let mut history = world.remove_resource::<PoseHistory>().expect("history");
        let mut old_ticks = history_copy(&history, last);
        let mut record = Duration::MAX;
        let mut old_record = Duration::MAX;
        for round in 0..3 {
            let first = last + 1 + round * 20;
            let start = Instant::now();
            for tick in first..first + 20 {
                record_without_anchors(&mut old_ticks, tick, &bodies_now, MAX_REWIND_TICKS);
            }
            old_record = old_record.min(start.elapsed());
            let start = Instant::now();
            for tick in first..first + 20 {
                history.record(tick, &bodies_now, &[], MAX_REWIND_TICKS);
            }
            record = record.min(start.elapsed());
        }
        println!(
            "near-rewind bodies={bodies} full_us_per_cast={:.1} near_us_per_cast={:.1} record_before_us_per_tick={:.0} record_after_us_per_tick={:.0} hits={}",
            full.as_secs_f64() * 1e6 / casts,
            near.as_secs_f64() * 1e6 / casts,
            old_record.as_secs_f64() * 1e6 / 20.0,
            record.as_secs_f64() * 1e6 / 20.0,
            near_hits.iter().filter(|hit| hit.is_some()).count(),
        );
    }
}

/// The kept records of `history` up to `last`, as the full rewind's history held them.
fn history_copy(history: &PoseHistory, last: u64) -> BTreeMap<u64, BTreeMap<String, PastBody>> {
    (last - MAX_REWIND_TICKS..=last)
        .filter_map(|tick| Some((tick, history.at(tick as f64)?)))
        .collect()
}

/// What recording a tick cost before scaling plan S5 (the records alone, no anchors or steps): a
/// copy of the old `PoseHistory::record`, the "before" of the record measurement.
fn record_without_anchors(
    ticks: &mut BTreeMap<u64, BTreeMap<String, PastBody>>,
    tick: u64,
    bodies: &[BodyState],
    depth: u64,
) {
    let recorded: BTreeMap<String, PastBody> = bodies
        .iter()
        .map(|body| {
            let past = PastBody {
                description: Some(body.description.clone()),
                translation: body.translation,
                rotation: body.rotation,
            };
            (body.name.clone(), past)
        })
        .collect();
    ticks.insert(tick, recorded);
    let newest = ticks.keys().next_back().copied().unwrap_or(tick);
    ticks.retain(|old, _| newest - old <= depth);
}
