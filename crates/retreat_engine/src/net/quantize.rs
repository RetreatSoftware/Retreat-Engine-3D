//! Smaller numbers on the wire (scaling plan S3, wire version 13): a body's position, rotation and
//! velocities travel as integers of a fixed step instead of `f32`s.
//!
//! **Steps and why they keep prediction exact.** A client compares its own prediction with the
//! server's state within `POSITION_TOLERANCE` (1e-3 m, and 1e-3 rad for rotations) and
//! `VELOCITY_TOLERANCE` (1e-2 m/s). Every step below rounds to at most a quarter of its tolerance,
//! so a prediction that matched the exact server value still matches the quantized one, and a
//! correction (which applies the quantized value) starts at most that far from the server:
//! - position: [`POSITION_STEP`] 1/4096 m, error at most 0.12 mm (tolerance 1 mm);
//! - linear and angular velocity: [`VELOCITY_STEP`] 1/1024 per second, error at most 0.0005
//!   (tolerance 0.01);
//! - rotation: "smallest three" (the largest component of the unit quaternion is left out and
//!   rebuilt; the other three lie in ±1/√2) at 16 bits each, angle error below 1e-4 rad
//!   (tolerance 1e-3). The identity rotation (every upright character) is one byte.
//!
//! Integers are postcard varints (zigzag for signed): a still velocity costs one byte instead of
//! four. Rejected: the server snapping its own simulation to the same steps every tick (both sides
//! would agree bit for bit, but every recorded `state.hash` and resting contact would change; the
//! tolerance already holds, proven by the tests below and the Dungeon-Crawler checks).
//!
//! [`quantize_body`] / [`dequantize_body`] are the one mapping between `BodyState` and the wire's
//! `WireBody`. Quantizing a dequantized value gives the same integers back (tested), so a value
//! that rests on the server rests on the wire.

use bevy::prelude::*;
use retreat_engine_api::{PhysicsBody, SyncedKind};
use serde::{Deserialize, Serialize};

use super::body_state::BodyState;

/// Metres per position unit on the wire.
pub const POSITION_STEP: f32 = 1.0 / 4096.0;
/// Units per second (m/s, rad/s) per velocity unit on the wire.
pub const VELOCITY_STEP: f32 = 1.0 / 1024.0;
/// Scale of a "smallest three" rotation component (they lie in ±1/√2).
const ROTATION_SCALE: f32 = 32767.0 * std::f32::consts::SQRT_2;

/// One number to the nearest step (non-finite numbers become 0; far beyond any map they clamp).
fn to_units(value: f32, step: f32) -> i32 {
    if !value.is_finite() {
        return 0;
    }
    (value / step)
        .round()
        .clamp(i32::MIN as f32, i32::MAX as f32) as i32
}

fn from_units(units: i32, step: f32) -> f32 {
    units as f32 * step
}

/// A vector in steps.
pub fn quantize_vec3(value: Vec3, step: f32) -> [i32; 3] {
    [
        to_units(value.x, step),
        to_units(value.y, step),
        to_units(value.z, step),
    ]
}

/// The vector of [`quantize_vec3`] units.
pub fn dequantize_vec3(units: [i32; 3], step: f32) -> Vec3 {
    Vec3::new(
        from_units(units[0], step),
        from_units(units[1], step),
        from_units(units[2], step),
    )
}

/// A rotation on the wire.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub enum WireRotation {
    /// No rotation (one byte).
    Identity,
    /// "Smallest three": which component was left out (0..4 for x, y, z, w) and the other three,
    /// in order, scaled to ±32767 over ±1/√2. The left-out one is positive.
    SmallestThree { largest: u8, rest: [i16; 3] },
}

/// A unit rotation to the wire form.
pub fn quantize_rotation(rotation: Quat) -> WireRotation {
    let rotation = if rotation.is_finite() && rotation.length_squared() > 0.0 {
        rotation.normalize()
    } else {
        Quat::IDENTITY
    };
    let mut components = rotation.to_array();
    let largest = (0..4)
        .max_by(|a, b| components[*a].abs().total_cmp(&components[*b].abs()))
        .unwrap_or(3);
    // q and -q are the same rotation: make the left-out component positive.
    if components[largest] < 0.0 {
        components = components.map(|value| -value);
    }
    let mut rest = [0i16; 3];
    let mut slot = 0;
    for (index, value) in components.iter().enumerate() {
        if index != largest {
            rest[slot] = (value * ROTATION_SCALE).round().clamp(-32767.0, 32767.0) as i16;
            slot += 1;
        }
    }
    if largest == 3 && rest == [0, 0, 0] {
        return WireRotation::Identity;
    }
    WireRotation::SmallestThree {
        largest: largest as u8,
        rest,
    }
}

/// The rotation of a wire form (a damaged `largest` reads as w).
pub fn dequantize_rotation(rotation: WireRotation) -> Quat {
    let WireRotation::SmallestThree { largest, rest } = rotation else {
        return Quat::IDENTITY;
    };
    let largest = usize::from(largest.min(3));
    let mut components = [0.0f32; 4];
    let mut slot = 0;
    let mut sum = 0.0;
    for (index, value) in components.iter_mut().enumerate() {
        if index != largest {
            *value = f32::from(rest[slot]) / ROTATION_SCALE;
            sum += *value * *value;
            slot += 1;
        }
    }
    components[largest] = (1.0 - sum).max(0.0).sqrt();
    Quat::from_array(components).normalize()
}

/// What a body is (sent when a client first gets it or it changed, see `state_delta.rs`).
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct WireBodyShape {
    pub description: PhysicsBody,
    pub synced: Vec<SyncedKind>,
}

/// One body on the wire: [`BodyState`] with quantized numbers.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct WireBody {
    pub name: String,
    pub shape: WireBodyShape,
    pub translation: [i32; 3],
    pub rotation: WireRotation,
    pub linear_velocity: [i32; 3],
    pub angular_velocity: [i32; 3],
    pub sleeping: bool,
}

/// The wire form of a body state.
pub fn quantize_body(body: &BodyState) -> WireBody {
    WireBody {
        name: body.name.clone(),
        shape: WireBodyShape {
            description: body.description.clone(),
            synced: body.synced.clone(),
        },
        translation: quantize_vec3(body.translation, POSITION_STEP),
        rotation: quantize_rotation(body.rotation),
        linear_velocity: quantize_vec3(body.linear_velocity, VELOCITY_STEP),
        angular_velocity: quantize_vec3(body.angular_velocity, VELOCITY_STEP),
        sleeping: body.sleeping,
    }
}

/// The body state a wire body stands for.
pub fn dequantize_body(body: &WireBody) -> BodyState {
    BodyState {
        name: body.name.clone(),
        description: body.shape.description.clone(),
        translation: dequantize_vec3(body.translation, POSITION_STEP),
        rotation: dequantize_rotation(body.rotation),
        linear_velocity: dequantize_vec3(body.linear_velocity, VELOCITY_STEP),
        angular_velocity: dequantize_vec3(body.angular_velocity, VELOCITY_STEP),
        sleeping: body.sleeping,
        synced: body.shape.synced.clone(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::net::{POSITION_TOLERANCE, VELOCITY_TOLERANCE, states_match};
    use retreat_engine_api::Replicated;
    use retreat_rng::RetreatRng;

    fn random(rng: &mut RetreatRng, range: f32) -> f32 {
        (rng.next_f32() * 2.0 - 1.0) * range
    }

    fn random_rotation(rng: &mut RetreatRng) -> Quat {
        Quat::from_xyzw(
            random(rng, 1.0),
            random(rng, 1.0),
            random(rng, 1.0),
            random(rng, 1.0),
        )
        .normalize()
    }

    fn body(rng: &mut RetreatRng) -> BodyState {
        BodyState {
            name: "box".to_string(),
            description: PhysicsBody::dynamic_cube(1.0),
            translation: Vec3::new(random(rng, 1000.0), random(rng, 50.0), random(rng, 1000.0)),
            rotation: random_rotation(rng),
            linear_velocity: Vec3::new(random(rng, 30.0), random(rng, 30.0), random(rng, 30.0)),
            angular_velocity: Vec3::new(random(rng, 20.0), random(rng, 20.0), random(rng, 20.0)),
            sleeping: false,
            synced: Replicated::full().kinds.into_iter().collect(),
        }
    }

    #[test]
    fn a_quantized_body_rounds_to_a_quarter_of_each_tolerance_or_less() {
        let mut rng = RetreatRng::from_seed(7);
        for _ in 0..20_000 {
            let exact = body(&mut rng);
            let back = dequantize_body(&quantize_body(&exact));
            assert!(
                exact.translation.distance(back.translation) <= POSITION_TOLERANCE / 4.0,
                "{:?} -> {:?}",
                exact.translation,
                back.translation
            );
            assert!(
                super::super::rotation_angle(exact.rotation, back.rotation)
                    <= POSITION_TOLERANCE / 4.0
            );
            assert!(
                exact.linear_velocity.distance(back.linear_velocity) <= VELOCITY_TOLERANCE / 4.0
            );
            assert!(
                exact.angular_velocity.distance(back.angular_velocity) <= VELOCITY_TOLERANCE / 4.0
            );
            assert!(
                states_match(&exact, &back),
                "a matching prediction still matches"
            );
        }
    }

    #[test]
    fn quantizing_a_dequantized_body_gives_the_same_values() {
        // Positions and velocities land on the same steps; a rotation whose two largest
        // components are almost equal may pick the other as largest, the same rotation.
        let mut rng = RetreatRng::from_seed(11);
        for _ in 0..20_000 {
            let wire = quantize_body(&body(&mut rng));
            let again = quantize_body(&dequantize_body(&wire));
            assert_eq!(again.translation, wire.translation);
            assert_eq!(again.linear_velocity, wire.linear_velocity);
            assert_eq!(again.angular_velocity, wire.angular_velocity);
            let (first, second) = (
                dequantize_rotation(wire.rotation),
                dequantize_rotation(again.rotation),
            );
            assert!(
                super::super::rotation_angle(first, second) < 1e-4,
                "{first:?} {second:?}"
            );
        }
    }

    #[test]
    fn the_rotation_angle_is_exact_for_small_angles_and_ignores_the_sign() {
        let base = Quat::from_euler(EulerRot::YXZ, 0.7, -0.3, 1.1);
        let turned = base * Quat::from_rotation_y(2e-4);
        let angle = super::super::rotation_angle(base, turned);
        assert!((angle - 2e-4).abs() < 1e-6, "{angle}");
        assert!(
            super::super::rotation_angle(base, -base) < 1e-6,
            "q and -q are one rotation"
        );
    }

    #[test]
    fn an_upright_still_body_is_small() {
        let still = BodyState {
            name: "player_1".to_string(),
            description: PhysicsBody::character(0.5, 0.3),
            translation: Vec3::new(12.25, 0.875, -3.5),
            rotation: Quat::IDENTITY,
            linear_velocity: Vec3::ZERO,
            angular_velocity: Vec3::ZERO,
            sleeping: false,
            synced: Replicated::full().kinds.into_iter().collect(),
        };
        let wire = quantize_body(&still);
        assert_eq!(wire.rotation, WireRotation::Identity);
        assert_eq!(dequantize_body(&wire), still, "steps of 1/4096 are exact");
        let fields = postcard::to_allocvec(&(
            wire.translation,
            wire.rotation,
            wire.linear_velocity,
            wire.angular_velocity,
        ))
        .unwrap();
        assert!(
            fields.len() <= 15,
            "pose and velocities take {} bytes",
            fields.len()
        );
    }

    #[test]
    fn opposite_quaternions_are_one_rotation_and_bad_numbers_do_not_panic() {
        let rotation = Quat::from_rotation_y(2.5);
        assert_eq!(quantize_rotation(rotation), quantize_rotation(-rotation));
        assert_eq!(
            quantize_rotation(Quat::from_xyzw(f32::NAN, 0.0, 0.0, 1.0)),
            WireRotation::Identity
        );
        assert_eq!(
            quantize_vec3(Vec3::new(f32::INFINITY, f32::NAN, 1.0), 1.0),
            [0, 0, 1]
        );
        let damaged = WireRotation::SmallestThree {
            largest: 200,
            rest: [i16::MAX, i16::MAX, i16::MAX],
        };
        assert!(dequantize_rotation(damaged).is_finite());
    }
}
