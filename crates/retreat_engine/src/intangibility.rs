//! Collision filtering for the contract's [`Intangible`] (`intangible.rs`): fixed bodies are in
//! one group, moving bodies in another, and an intangible body only meets the fixed group.
//!
//! The groups are written onto the physics library's colliders directly, every tick where they
//! differ: the colliders are rewound with the physics snapshot while `Intangible` is rewound with
//! the module state, and comparing against the collider itself keeps them in step.
//!
//! **Fixed bodies are checked only when something about them may have changed (2026-12-10):** a
//! new body, a changed `PhysicsBody`, `Intangible` added or removed, a body whose Rapier body did
//! not exist yet, and all of them after any restore (`PhysicsRestores`: a restore can write a fixed
//! body's colliders back). A map is mostly fixed bodies; checking each one every tick cost
//! Dungeon-Crawler's server 0.75 ms a tick with 2,000 bodies. Moving bodies are checked every tick.
//!
//! Command: `physics.set_intangible <name> <0|1>`.

use std::collections::HashSet;

use bevy::prelude::*;
use bevy_rapier3d::plugin::context::{RapierContextColliders, RapierRigidBodySet};
use bevy_rapier3d::rapier::geometry::{Group, InteractionGroups, InteractionTestMode};
use retreat_engine_api::{
    CommandArgs, CommandOutcome, CommandResult, Intangible, PhysicsBody, PhysicsBodyKind,
};

use crate::entity_names::find_unique_entity_by_name;
use crate::physics::PhysicsProxy;
use crate::physics_snapshot::PhysicsRestores;

const FIXED_GROUP: Group = Group::GROUP_1;
const MOVING_GROUP: Group = Group::GROUP_2;
const INTANGIBLE_GROUP: Group = Group::GROUP_3;

/// The collision groups of a body.
fn groups(kind: PhysicsBodyKind, intangible: bool) -> InteractionGroups {
    let (memberships, filter) = if intangible {
        (INTANGIBLE_GROUP, FIXED_GROUP)
    } else if kind == PhysicsBodyKind::Fixed {
        (FIXED_GROUP, Group::ALL)
    } else {
        (MOVING_GROUP, Group::ALL)
    };
    InteractionGroups::new(memberships, filter, InteractionTestMode::And)
}

/// What [`apply_collision_groups`] remembers about fixed bodies between ticks.
#[derive(Default)]
pub(crate) struct FixedBodiesToCheck {
    /// False until the first full check.
    checked_once: bool,
    /// The restore count at the last full check.
    restores_seen: u64,
    /// Fixed bodies to check next time (changed, or their Rapier body did not exist yet).
    pending: HashSet<Entity>,
}

/// Gives every body's colliders the groups its kind and [`Intangible`] ask for: every moving body
/// each tick, a fixed body when it may have changed (module docs).
#[allow(clippy::type_complexity)]
pub(crate) fn apply_collision_groups(
    owners: Query<(Entity, &PhysicsBody, &PhysicsProxy, Has<Intangible>)>,
    changed: Query<
        Entity,
        (
            With<PhysicsBody>,
            Or<(
                Changed<PhysicsProxy>,
                Changed<PhysicsBody>,
                Added<Intangible>,
            )>,
        ),
    >,
    mut no_longer_intangible: RemovedComponents<Intangible>,
    restores: Option<Res<PhysicsRestores>>,
    mut fixed: Local<FixedBodiesToCheck>,
    mut contexts: Query<(&RapierRigidBodySet, &mut RapierContextColliders)>,
) {
    let Ok((bodies, mut context)) = contexts.single_mut() else {
        return;
    };
    let restores = restores.map_or(0, |restores| restores.0);
    let check_all_fixed = !fixed.checked_once || restores != fixed.restores_seen;
    fixed.checked_once = true;
    fixed.restores_seen = restores;
    fixed.pending.extend(changed.iter());
    fixed.pending.extend(no_longer_intangible.read());
    let mut apply = |body: &PhysicsBody, proxy: &PhysicsProxy, intangible: bool| -> bool {
        let wanted = groups(body.kind, intangible);
        let Some(rigid_body) = bodies
            .entity2body()
            .get(&proxy.entity())
            .and_then(|handle| bodies.bodies.get(*handle))
        else {
            return false;
        };
        for collider in rigid_body.colliders() {
            let differs = context
                .colliders
                .get(*collider)
                .is_some_and(|collider| collider.collision_groups() != wanted);
            if differs && let Some(collider) = context.colliders.get_mut(*collider) {
                collider.set_collision_groups(wanted);
            }
        }
        true
    };
    if check_all_fixed {
        fixed.pending.clear();
    }
    let mut not_ready: Vec<Entity> = Vec::new();
    for (entity, body, proxy, intangible) in &owners {
        let is_fixed = body.kind == PhysicsBodyKind::Fixed;
        if is_fixed && !check_all_fixed {
            continue;
        }
        if !apply(body, proxy, intangible) && is_fixed {
            not_ready.push(entity);
        }
    }
    let pending: Vec<Entity> = fixed.pending.drain().collect();
    for entity in pending {
        let Ok((_, body, proxy, intangible)) = owners.get(entity) else {
            continue;
        };
        if body.kind == PhysicsBodyKind::Fixed && !apply(body, proxy, intangible) {
            not_ready.push(entity);
        }
    }
    fixed.pending.extend(not_ready);
}

/// `physics.set_intangible <name> <0|1>`.
pub(crate) fn set_intangible_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let name: String = args.parse(0, "name")?;
    let on: u8 = args.parse(1, "on")?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    if !world.entity(entity).contains::<PhysicsBody>() {
        return Err(args.failure(format!("`{name}` is not a physics body")));
    }
    if on == 0 {
        world.entity_mut(entity).remove::<Intangible>();
    } else {
        world.entity_mut(entity).insert(Intangible);
    }
    Ok(CommandOutcome::Continue)
}
