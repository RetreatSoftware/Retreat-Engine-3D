//! The replicated state of physics bodies: what a server sends and a client applies.
//!
//! A [`BodyState`] is library-neutral data keyed by the game entity's `Name`: its description (kind
//! and shape, so a client can create a body it has not seen), pose, velocities and whether it is
//! asleep. [`read_body_states`] collects it from the world; [`apply_body_states`] writes it onto the
//! bodies of a client. Both are the only places in the net code that touch Rapier's body set.

use bevy::prelude::*;
use bevy_rapier3d::plugin::context::RapierRigidBodySet;
use retreat_engine_api::{PhysicsBody, PhysicsBodyKind, Replicated, RetiredEntity, SyncedKind};
use serde::{Deserialize, Serialize};

use crate::physics::PhysicsProxy;

/// One body's replicated state.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct BodyState {
    /// `Name` of the game entity (unique; the key on every machine).
    pub name: String,
    /// Kind, shape and offset: enough to create the body on a client that lacks it.
    pub description: PhysicsBody,
    pub translation: Vec3,
    pub rotation: Quat,
    pub linear_velocity: Vec3,
    pub angular_velocity: Vec3,
    pub sleeping: bool,
    /// The kinds this body replicates (sorted, from its `Replicated`). A field whose kind is not
    /// listed is zero here (identity rotation, `false`) and is never applied.
    pub synced: Vec<SyncedKind>,
}

/// The state of every physics body, sorted by name.
pub fn read_body_states(world: &mut World) -> Vec<BodyState> {
    read_states_of(world, |_, _| true)
}

/// The state of every body `wanted` keeps (its description and `Replicated`), sorted by name. The
/// filter runs before anything is copied, so the skipped bodies cost no name or description copy.
fn read_states_of(
    world: &mut World,
    wanted: impl Fn(&PhysicsBody, &Replicated) -> bool,
) -> Vec<BodyState> {
    let default_replicated = Replicated::default();
    let mut owners = world.query_filtered::<(
        &Name,
        &PhysicsBody,
        &PhysicsProxy,
        Option<&Replicated>,
    ), Without<RetiredEntity>>();
    let owner_list: Vec<(String, PhysicsBody, Entity, Replicated)> = owners
        .iter(world)
        .filter(|(_, body, _, replicated)| wanted(body, replicated.unwrap_or(&default_replicated)))
        .map(|(name, body, proxy, replicated)| {
            (
                name.as_str().to_string(),
                body.clone(),
                proxy.entity(),
                replicated.cloned().unwrap_or_default(),
            )
        })
        .collect();
    let mut sets = world.query::<&RapierRigidBodySet>();
    let Ok(set) = sets.single(world) else {
        return Vec::new();
    };
    let mut states: Vec<BodyState> = owner_list
        .into_iter()
        .filter_map(|(name, description, proxy, replicated)| {
            let handle = *set.entity2body().get(&proxy)?;
            let body = set.bodies.get(handle)?;
            let mut state = BodyState {
                name,
                description,
                translation: Vec3::ZERO,
                rotation: Quat::IDENTITY,
                linear_velocity: Vec3::ZERO,
                angular_velocity: Vec3::ZERO,
                sleeping: false,
                synced: replicated.kinds.iter().copied().collect(),
            };
            if replicated.syncs(SyncedKind::Pose) {
                state.translation = body.translation();
                state.rotation = *body.rotation();
            }
            if replicated.syncs(SyncedKind::Velocity) {
                state.linear_velocity = body.linvel();
                state.angular_velocity = body.angvel();
            }
            if replicated.syncs(SyncedKind::Sleeping) {
                state.sleeping = body.is_sleeping();
            }
            Some(state)
        })
        .collect();
    states.sort_by(|left, right| left.name.cmp(&right.name));
    states
}

/// True when a body is part of the replicated state: it moves (dynamic or character) and its
/// `Replicated` lists at least one kind. This is the one rule for "is replicated": the server's
/// state, the client's history and the client's apply step all use it. Fixed bodies never move and
/// every machine has them from its own scene, so they are not sent.
fn is_replicated_body(kind: PhysicsBodyKind, syncs_something: bool) -> bool {
    kind != PhysicsBodyKind::Fixed && syncs_something
}

/// The state of every replicated body (see `is_replicated_body`), sorted by name.
///
/// Fixed bodies are left out before their state is read: the server reads this every tick, and a
/// map is mostly fixed bodies (Dungeon-Crawler's 180 m mines in twelve slots: 2,000 bodies, of
/// which about 70 move; reading all and dropping the fixed ones cost about 1 ms a tick, 2026-12-10).
pub fn read_replicated_body_states(world: &mut World) -> Vec<BodyState> {
    read_states_of(world, |body, replicated| {
        is_replicated_body(body.kind, !replicated.kinds.is_empty())
    })
}

/// Puts every replicated dynamic body's synced pose (position and rotation) on the wire's steps
/// (`quantize.rs`), in the Rapier body set, without waking it; returns how many bodies moved.
///
/// **Why (scaling plan S3, decided 2026-12-08):** the wire carries values rounded to these steps. A
/// correction applies them, so without snapping a corrected client stays up to 0.12 mm off the
/// server for good, and any module value computed from positions (a ray's distance) then differs
/// on every state and corrects forever (found by `net_character.rs`
/// `lag_jitter_and_loss_are_corrected_and_converge`). The server and every predicting client call
/// this after each tick, so both hold exactly the pose the wire carries and a correction restores
/// the server's very pose. Velocities are not snapped: cutting or rounding a resting body's
/// leftover velocity every tick disturbed Rapier's resting contacts (boxes crept or stacks
/// drifted apart between server and client, `net_harness.rs`); a correction applies the wire's
/// velocity, at most half a step (0.0005) from the server's, within `VELOCITY_TOLERANCE`, and the
/// pose snapped every tick absorbs what that difference moves. Only networked apps snap (`server_after_tick`, `client_after_tick`), so
/// single-player runs and recorded `state.hash` values do not change.
pub fn snap_replicated_bodies_to_wire_steps(world: &mut World) -> usize {
    use super::quantize::{
        POSITION_STEP, dequantize_rotation, dequantize_vec3, quantize_rotation, quantize_vec3,
    };
    // Fixed bodies (most of a map) are skipped before anything else: this runs every tick.
    let mut owners = world.query_filtered::<(
        Entity,
        &PhysicsBody,
        &PhysicsProxy,
        Option<&Replicated>,
    ), Without<RetiredEntity>>();
    let targets: Vec<(Entity, Entity)> = owners
        .iter(world)
        .filter(|(_, body, _, replicated)| {
            body.kind != PhysicsBodyKind::Fixed
                && replicated.is_none_or(|replicated| replicated.kinds.contains(&SyncedKind::Pose))
        })
        .map(|(owner, _, proxy, _)| (owner, proxy.entity()))
        .collect();
    let mut sets = world.query::<&mut RapierRigidBodySet>();
    let Ok(mut set) = sets.single_mut(world) else {
        return 0;
    };
    let mut moved: Vec<(Entity, Vec3, Quat)> = Vec::new();
    for (owner, proxy) in targets {
        let Some(handle) = set.entity2body().get(&proxy).copied() else {
            continue;
        };
        let Some(body) = set.bodies.get_mut(handle) else {
            continue;
        };
        if !body.is_dynamic() {
            continue;
        }
        let translation = body.translation();
        let snapped_translation =
            dequantize_vec3(quantize_vec3(translation, POSITION_STEP), POSITION_STEP);
        let rotation = *body.rotation();
        let snapped_rotation = dequantize_rotation(quantize_rotation(rotation));
        if snapped_translation == translation && snapped_rotation == rotation {
            continue;
        }
        body.set_translation(snapped_translation, false);
        body.set_rotation(snapped_rotation, false);
        moved.push((owner, snapped_translation, snapped_rotation));
    }
    // The game entity reads the snapped pose at once (what `sync_body_readouts` does for every
    // body; only the moved ones here).
    for (owner, translation, rotation) in &moved {
        if let Some(mut transform) = world.get_mut::<Transform>(*owner) {
            transform.translation = *translation;
            transform.rotation = *rotation;
        }
    }
    moved.len()
}

/// Names in a state list that no body in the world has, and names in the world that the list lacks.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct ApplyReport {
    /// In the state list, not in the world: the caller may create them.
    pub unknown_to_world: Vec<String>,
    /// In the world, not in the state list.
    pub missing_from_states: Vec<String>,
}

/// Writes `states` onto the matching bodies (pose, velocities, sleeping) and reports the names that
/// did not match. Fixed bodies are left alone (they never move).
pub fn apply_body_states(world: &mut World, states: &[BodyState]) -> ApplyReport {
    // Retired bodies are not part of the shared state (see `retired_bodies.rs`): not matched and
    // never created again from a state.
    let mut owners = world.query_filtered::<(
        &Name,
        &PhysicsBody,
        &PhysicsProxy,
        Option<&Replicated>,
    ), Without<RetiredEntity>>();
    let retired_names: Vec<String> = world
        .query_filtered::<&Name, With<RetiredEntity>>()
        .iter(world)
        .map(|name| name.as_str().to_string())
        .collect();
    // Only replicated bodies can be missing from a state list.
    let proxies: Vec<(String, Entity, Replicated)> = owners
        .iter(world)
        .filter_map(|(name, body, proxy, replicated)| {
            let syncs_something = replicated.is_none_or(|replicated| !replicated.kinds.is_empty());
            is_replicated_body(body.kind, syncs_something).then(|| {
                (
                    name.as_str().to_string(),
                    proxy.entity(),
                    replicated.cloned().unwrap_or_default(),
                )
            })
        })
        .collect();
    let mut report = ApplyReport::default();
    let mut sets = world.query::<&mut RapierRigidBodySet>();
    let Ok(mut set) = sets.single_mut(world) else {
        report.unknown_to_world = states.iter().map(|state| state.name.clone()).collect();
        return report;
    };
    for state in states {
        if retired_names.contains(&state.name) {
            continue;
        }
        let found = proxies.iter().find(|(name, _, _)| *name == state.name);
        let Some(handle) = found.and_then(|(_, proxy, _)| set.entity2body().get(proxy).copied())
        else {
            report.unknown_to_world.push(state.name.clone());
            continue;
        };
        let Some(body) = set.bodies.get_mut(handle) else {
            report.unknown_to_world.push(state.name.clone());
            continue;
        };
        if !body.is_dynamic() {
            continue;
        }
        // The server's declaration decides what it sent, so apply exactly the kinds it listed.
        if state.synced.contains(&SyncedKind::Pose) {
            body.set_translation(state.translation, false);
            body.set_rotation(state.rotation, false);
        }
        if state.synced.contains(&SyncedKind::Velocity) {
            body.set_linvel(state.linear_velocity, false);
            body.set_angvel(state.angular_velocity, false);
        }
        if state.synced.contains(&SyncedKind::Sleeping) {
            if state.sleeping {
                body.sleep();
            } else {
                body.wake_up(false);
            }
        }
    }
    for (name, _, _) in &proxies {
        if !states.iter().any(|state| state.name == *name) {
            report.missing_from_states.push(name.clone());
        }
    }
    report.missing_from_states.sort();
    report.unknown_to_world.sort();
    report
}
