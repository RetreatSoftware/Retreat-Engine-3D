//! Lag compensation: judging a shot against what the shooter saw. The engine implements it
//! (`retreat_engine/src/net/lag_compensation.rs`); it knows no weapons.
//!
//! **How it fits together.**
//! 1. A client draws the other players from the server's own past states: give their entities
//!    [`crate::RemoteInterpolation`]. [`NetViewTick`] says which server tick they are drawn at.
//! 2. The client's fire input carries that number:
//!    `rifle.fire <yaw> <pitch> <view_tick>`.
//! 3. The command (the same line on the server and in the shooter's prediction) casts with
//!    [`cast_ray_at`]: every moving body is where it was at that server tick; fixed bodies are
//!    where they are. Exclude the shooter, and anything that cannot be hit now (a dead player).
//!
//! The view tick is a client's claim. The server keeps [`MAX_REWIND_TICKS`] ticks of history and
//! treats an older (or newer) number as the nearest it has, so a client cannot shoot further into
//! the past than that. Only poses are rewound: check health and the like against the present.

use bevy::prelude::*;

use crate::{CastHit, RayCast, ShapeCast};

/// How far back the server can look: one second at 64 ticks per second.
pub const MAX_REWIND_TICKS: u64 = 64;

/// On a client, the server tick (with a fraction) at which entities with
/// [`crate::RemoteInterpolation`] are drawn now; `None` on a server, without a network and before
/// the first state. Written by the engine every live fixed tick.
#[derive(Resource, Default, Debug, Clone, Copy, PartialEq)]
pub struct NetViewTick(pub Option<f64>);

impl NetViewTick {
    /// The number to put in an input line: the view tick, or 0 (= "now") without one.
    pub fn for_input(&self) -> f64 {
        self.0.unwrap_or(0.0)
    }
}

/// The engine's lag-compensated cast functions (a resource the engine installs).
#[derive(Resource, Clone, Copy)]
pub struct LagCaster {
    pub ray: fn(&mut World, &RayCast, f64) -> Option<CastHit>,
    pub shape: fn(&mut World, &ShapeCast, f64) -> Option<CastHit>,
}

fn caster(world: &World) -> LagCaster {
    *world
        .get_resource::<LagCaster>()
        .expect("no LagCaster: add the engine's PhysicsPlugin (or insert a LagCaster in a test)")
}

/// [`crate::cast_ray`] against the moving bodies as they were at server tick `view_tick`. A tick of
/// 0 or less, or no history (single player), casts against the present. A hit on a body that has
/// since been removed reports its (retired) entity and name.
pub fn cast_ray_at(world: &mut World, cast: &RayCast, view_tick: f64) -> Option<CastHit> {
    (caster(world).ray)(world, cast, view_tick)
}

/// [`crate::cast_shape`] against the moving bodies as they were at server tick `view_tick`.
pub fn cast_shape_at(world: &mut World, cast: &ShapeCast, view_tick: f64) -> Option<CastHit> {
    (caster(world).shape)(world, cast, view_tick)
}

/// A swing (crawler plan CE5): balls swept from `origin` outwards along `rays` directions spread
/// evenly across an arc of `arc_degrees` around `forward`, turning about `up` (a level swing turns
/// about +Y), each up to `reach`. What a swing touches is what any of its balls meets first: a wall
/// stops its ball, a body behind another on the same ball is not touched.
#[derive(Clone, Debug, PartialEq)]
pub struct ArcCast {
    pub origin: Vec3,
    /// The middle of the arc (any non-zero length).
    pub forward: Vec3,
    /// The axis the arc turns about (any non-zero length, not parallel to `forward`).
    pub up: Vec3,
    /// The whole arc, 0 (one straight thrust) to 360.
    pub arc_degrees: f32,
    pub reach: f32,
    /// Radius of each ball.
    pub radius: f32,
    /// How many balls (at least 1; 1 is a thrust along `forward`).
    pub rays: u32,
    /// Entities with a `PhysicsBody` to ignore (the swinger).
    pub exclude: Vec<Entity>,
}

/// The unit directions of an arc's balls, from one end to the other (pure). Empty when `forward`
/// or `up` is zero or not finite.
pub fn arc_directions(forward: Vec3, up: Vec3, arc_degrees: f32, rays: u32) -> Vec<Vec3> {
    let (Some(forward), Some(axis)) = (forward.try_normalize(), up.try_normalize()) else {
        return Vec::new();
    };
    if !arc_degrees.is_finite() {
        return Vec::new();
    }
    let rays = rays.max(1);
    let arc = arc_degrees.clamp(0.0, 360.0).to_radians();
    (0..rays)
        .map(|index| {
            let angle = if rays == 1 {
                0.0
            } else {
                -arc / 2.0 + arc * index as f32 / (rays - 1) as f32
            };
            // Rodrigues' rotation with `ops`, so every platform gets the same bits.
            let (sin, cos) = bevy::math::ops::sin_cos(angle);
            let turned =
                forward * cos + axis.cross(forward) * sin + axis * axis.dot(forward) * (1.0 - cos);
            turned.normalize_or_zero()
        })
        .collect()
}

/// Every body a swing touches as the moving bodies were at server tick `view_tick` (see
/// [`ArcCast`]), each once (its nearest touch), sorted by name.
pub fn cast_arc_at(world: &mut World, cast: &ArcCast, view_tick: f64) -> Vec<CastHit> {
    let mut hits: Vec<CastHit> = Vec::new();
    for direction in arc_directions(cast.forward, cast.up, cast.arc_degrees, cast.rays) {
        let ball = ShapeCast {
            shape: crate::PhysicsShape::Ball {
                radius: cast.radius,
            },
            origin: cast.origin,
            rotation: Quat::IDENTITY,
            direction,
            max_distance: cast.reach,
            exclude: cast.exclude.clone(),
        };
        let Some(hit) = cast_shape_at(world, &ball, view_tick) else {
            continue;
        };
        match hits.iter_mut().find(|known| known.entity == hit.entity) {
            Some(known) if hit.distance < known.distance => *known = hit,
            Some(_) => {}
            None => hits.push(hit),
        }
    }
    hits.sort_by(|a, b| a.name.cmp(&b.name));
    hits
}

#[cfg(test)]
mod arc_tests {
    use super::*;

    #[test]
    fn an_arc_spreads_its_balls_evenly_about_the_axis() {
        let directions = arc_directions(Vec3::NEG_Z, Vec3::Y, 90.0, 3);
        assert_eq!(directions.len(), 3);
        assert!(directions[1].abs_diff_eq(Vec3::NEG_Z, 1e-6));
        let half = 45.0_f32.to_radians();
        for end in [directions[0], directions[2]] {
            assert!((end.dot(Vec3::NEG_Z) - half.cos()).abs() < 1e-5, "{end}");
            assert!(end.y.abs() < 1e-6);
        }
        assert!(directions[0].x * directions[2].x < 0.0, "one to each side");
        assert_eq!(
            arc_directions(Vec3::NEG_Z, Vec3::Y, 90.0, 1),
            vec![Vec3::NEG_Z]
        );
        assert!(arc_directions(Vec3::ZERO, Vec3::Y, 90.0, 3).is_empty());
    }
}
