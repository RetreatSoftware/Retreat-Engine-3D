//! Rollback: capture the simulation state (physics and module state) and restore it later, so a
//! client can rewind to an earlier tick and re-simulate (client-side prediction, FRAMEWORK.md §12).
//! Module state (`NetState` components) is captured and restored by `net/module_state.rs`.
//!
//! **What a snapshot holds (decided 2026-12-03, Dungeon-Crawler's mines in all twelve gate slots:
//! about 1500 fixed boxes on every predicting client).** Fixed bodies never move, so nothing about
//! them needs saving for a rewind. A snapshot copies:
//! - the Rapier body and colliders of every **moving** (not fixed) body, one by one;
//! - Rapier's island manager, broad phase, narrow phase, CCD solver, integration parameters and
//!   joints whole: they carry the contact pairs, warm-start impulses and the broad-phase tree's
//!   history, and a replay is bit-exact only when they are the captured ones
//!   (`physics_snapshot_cost.rs` proves a rewind ends where a run without one ends);
//! - the `Transform` of every moving proxy (the state hash reads those).
//!
//! Restoring writes those values back onto the existing physics world: fixed bodies and their
//! colliders stay untouched. The lists of body entities, names and moving handles are shared
//! between consecutive snapshots while no body is added or removed ([`BodyListCache`], kept current
//! by observers, so an unchanged world costs no walk over its bodies).
//!
//! **Bodies that appear or disappear inside the rollback window.**
//! - A body spawned after the capture is despawned by `restore_physics` (with its proxy), and its
//!   Rapier body is removed at once, newest first, so the replay that spawns it again (under the
//!   same `Name`) gets the same Rapier slot.
//! - A body *retired* after the capture (`RemovePhysicsBody`, see `retired_bodies.rs`) is
//!   un-retired by `restore_physics`; the replay retires it again. A moving body's Rapier state comes
//!   back with the snapshot; a fixed one's from [`FixedBodiesBeforeRetirement`], recorded when it was
//!   retired (a fixed body is the same at the capture and at its retirement).
//! - A fixed body whose map zone turned off or on after the capture (`map_zones.rs`) gets back the
//!   Rapier state it had at the capture, from [`FixedBodyZoneChanges`] (recorded just before every
//!   change; a fixed body's state only changes there), and its out-of-physics marker with it; the
//!   replay applies the zones again.
//! - A body despawned directly after the capture cannot be brought back (its game entity's other
//!   components are not ours to recreate), so `restore_physics` refuses with
//!   [`RollbackError::BodiesDespawned`] and changes nothing. Remove bodies with `RemovePhysicsBody`.
//!
//! Restoring is exact when those rules hold: the same inputs resimulate to the same `state.hash`.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::sync::Arc;
use std::time::Duration;

use bevy::prelude::*;
use bevy_rapier3d::plugin::context::{
    RapierContextColliders, RapierContextJoints, RapierContextSimulation, RapierRigidBodySet,
};
use bevy_rapier3d::prelude::{RapierColliderHandle, RapierRigidBodyHandle, RigidBody};
use bevy_rapier3d::rapier::data::HasModifiedFlag;
use bevy_rapier3d::rapier::dynamics::{
    CCDSolver, IntegrationParameters, IslandManager, RigidBody as RapierBody, RigidBodyHandle,
};
use bevy_rapier3d::rapier::geometry::{
    Collider as RapierCollider, ColliderHandle, DefaultBroadPhase, NarrowPhase,
};
use retreat_engine_api::{
    PhysicsBody, PhysicsTeleport, PhysicsVelocityChange, PhysicsVelocitySet, PredictedSpawn,
    RetiredEntity, SimulationRng,
};

use crate::net::module_state::{
    ModuleStateSnapshot, capture_module_state, restore_module_state, set_aside,
};
use crate::physics::sync_body_readouts;

/// Everything needed to rewind the physics world to the moment of capture.
pub struct PhysicsSnapshot {
    /// Rapier's state of every moving body, by handle.
    moving_bodies: Vec<(RigidBodyHandle, RapierBody)>,
    /// The colliders of those bodies, by handle.
    moving_colliders: Vec<(ColliderHandle, RapierCollider)>,
    islands: IslandManager,
    broad_phase: DefaultBroadPhase,
    narrow_phase: NarrowPhase,
    ccd_solver: CCDSolver,
    integration_parameters: IntegrationParameters,
    joints: RapierContextJoints,
    /// The `Transform` of every moving proxy.
    transforms: Vec<(Entity, Transform)>,
    /// The simulation RNG: a replay that spawns or rolls random values must see the same numbers.
    rng: Option<SimulationRng>,
    /// How much fixed time had passed (`Time<Fixed>`): sounds, animation and the like measure time
    /// with it, so a replay must not run it twice.
    fixed_elapsed: Duration,
    /// Body entities and names at capture time (shared with the snapshots before it while no body
    /// was added or removed, see [`BodyListCache`]).
    lists: Arc<BodyLists>,
    /// Entities that were retired at capture time.
    retired: BTreeSet<Entity>,
    /// Motion requests not applied yet (their bodies did not exist).
    requests: PendingMotion,
    /// Every registered module component (`NetState`).
    module_state: ModuleStateSnapshot,
}

impl PhysicsSnapshot {
    /// How many Rapier bodies this snapshot copied (only moving ones; for tests and measurements).
    pub fn copied_body_count(&self) -> usize {
        self.moving_bodies.len()
    }

    /// How many Rapier colliders this snapshot copied (those of moving bodies).
    pub fn copied_collider_count(&self) -> usize {
        self.moving_colliders.len()
    }
}

/// Why a snapshot could not be restored.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum RollbackError {
    /// There is not exactly one Rapier context.
    NoPhysicsContext(String),
    /// Bodies that existed at capture time are gone (names, sorted).
    BodiesDespawned(Vec<String>),
    /// Entities with module state at capture time are gone (names, sorted).
    StateEntitiesDespawned(Vec<String>),
}

impl std::fmt::Display for RollbackError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            RollbackError::NoPhysicsContext(reason) => {
                write!(f, "there is not exactly one Rapier context: {reason}")
            }
            RollbackError::BodiesDespawned(names) => write!(
                f,
                "physics bodies {} were despawned after the snapshot was captured and cannot be \
                 brought back; delay despawning bodies until the rollback window has passed",
                names.join(", ")
            ),
            RollbackError::StateEntitiesDespawned(names) => write!(
                f,
                "entities {} with module state were despawned after the snapshot was captured and \
                 cannot be brought back; remove them with `RemoveNetEntity`, never by despawning",
                names.join(", ")
            ),
        }
    }
}

impl std::error::Error for RollbackError {}

/// Adds what snapshots need to stay cheap and exact: the observers that keep [`BodyListVersion`]
/// current and record the order Rapier received bodies in, and [`FixedBodiesBeforeRetirement`].
/// `PhysicsPlugin` calls it.
pub(crate) fn add_snapshot_bookkeeping(app: &mut App) {
    let writeback = app
        .world_mut()
        .register_system(bevy_rapier3d::plugin::systems::writeback_rigid_bodies);
    app.insert_resource(RapierWriteback(writeback));
    app.init_resource::<BodyListVersion>()
        .init_resource::<FixedBodiesBeforeRetirement>()
        .init_resource::<FixedBodyZoneChanges>()
        .init_resource::<PhysicsRestores>()
        .add_observer(note_body_component_added)
        .add_observer(note_body_component_removed)
        .add_observer(note_rapier_body_added)
        .add_observer(note_rapier_body_removed);
}

/// bevy_rapier's own writeback system, registered once so a restore can run it.
#[derive(Resource)]
struct RapierWriteback(bevy::ecs::system::SystemId);

/// Runs bevy_rapier's writeback right after a restore, so its record of the pose it last wrote to
/// each proxy (`RapierRigidBodySet::last_body_transform_set`, private, so not in the snapshot) is
/// the restored pose again, and the proxies' `Transform`s are marked changed with that pose.
///
/// Why (regression of engine 087501f, found 2026-12-07 by the default network scenario: 212
/// corrections against a limit of 200): restore used to swap in the cloned body set, which carried
/// that record from capture time. Since restore writes bodies in place, the live record stayed at
/// the pose written by the last live step, and that step's pending `Changed<Transform>` survived the
/// restore. The replay's first step then propagated the proxy's pose, found it different from the
/// stale record and wrote the client's old pose over the server's state just applied (and woke the
/// body), so every later state disagreed again and corrections never stopped. After this writeback
/// the record equals the propagated pose and bevy_rapier sees no game edit. Regression test:
/// `corrections_stop_once_a_mispredicted_world_comes_to_rest` (`tests/engine/net_harness.rs`).
fn write_back_rapier_poses(world: &mut World) {
    let result = match world.get_resource::<RapierWriteback>().map(|found| found.0) {
        Some(system) => world.run_system(system).map_err(|error| error.to_string()),
        None => {
            use bevy::ecs::system::RunSystemOnce;
            world
                .run_system_once(bevy_rapier3d::plugin::systems::writeback_rigid_bodies)
                .map_err(|error| error.to_string())
        }
    };
    if let Err(error) = result {
        warn!(
            "restore_physics: bevy_rapier's writeback could not run after the restore ({error});              the replay may write stale proxy poses into Rapier. Is the physics plugin added?"
        );
    }
}

/// Changes whenever a body entity, proxy, Rapier body or Rapier collider appears or disappears, so
/// [`BodyListCache`] knows when its lists are stale without walking the world. Also numbers the
/// proxies in the order Rapier received their bodies (`insertion_order`), so a restore can remove
/// bodies spawned after its capture newest first.
#[derive(Resource, Default)]
pub(crate) struct BodyListVersion {
    version: u64,
    next_insertion: u64,
    insertion_order: HashMap<Entity, u64>,
}

fn note_body_component_added(
    _added: On<Add<(PhysicsBody, RigidBody, RapierColliderHandle)>>,
    mut version: ResMut<BodyListVersion>,
) {
    version.version += 1;
}

fn note_body_component_removed(
    removed: On<Remove<(PhysicsBody, RigidBody, RapierColliderHandle)>>,
    mut version: ResMut<BodyListVersion>,
    mut before_retirement: ResMut<FixedBodiesBeforeRetirement>,
    mut zone_changes: ResMut<FixedBodyZoneChanges>,
) {
    version.version += 1;
    before_retirement.0.remove(&removed.entity);
    zone_changes.0.remove(&removed.entity);
}

/// bevy_rapier inserts `RapierRigidBodyHandle` right after it put the body into Rapier's set, in
/// the same order, so this numbering is Rapier's insertion order.
fn note_rapier_body_added(
    added: On<Add<RapierRigidBodyHandle>>,
    mut version: ResMut<BodyListVersion>,
) {
    let version = &mut *version;
    version.version += 1;
    version
        .insertion_order
        .insert(added.entity, version.next_insertion);
    version.next_insertion += 1;
}

fn note_rapier_body_removed(
    removed: On<Remove<RapierRigidBodyHandle>>,
    mut version: ResMut<BodyListVersion>,
) {
    version.version += 1;
    version.insertion_order.remove(&removed.entity);
}

/// Rapier's state of fixed bodies at their retirement, by proxy: a restore to before the retirement
/// writes it back (snapshots copy no fixed body). Entries leave with their proxy.
#[derive(Resource, Default)]
pub(crate) struct FixedBodiesBeforeRetirement(HashMap<Entity, RapierParts>);

/// One body and its colliders, as Rapier holds them.
struct RapierParts {
    body: (RigidBodyHandle, RapierBody),
    colliders: Vec<(ColliderHandle, RapierCollider)>,
}

/// Called by `retire_requested_bodies` just before it disables `proxy`'s body: a fixed body's
/// Rapier state is kept for a restore to before this tick.
pub(crate) fn remember_fixed_body_before_retirement(world: &mut World, proxy: Entity) {
    let Some(parts) = fixed_body_parts(world, proxy) else {
        return;
    };
    if let Some(mut kept) = world.get_resource_mut::<FixedBodiesBeforeRetirement>() {
        kept.0.insert(proxy, parts);
    }
}

/// A fixed body's Rapier body and colliders as they are now, by its proxy; `None` for a proxy
/// without a Rapier body or with a moving one.
fn fixed_body_parts(world: &mut World, proxy: Entity) -> Option<RapierParts> {
    let mut contexts = world.query::<(&RapierRigidBodySet, &RapierContextColliders)>();
    let (bodies, colliders) = contexts.single(world).ok()?;
    let handle = bodies.entity2body().get(&proxy).copied()?;
    let body = bodies.bodies.get(handle).filter(|body| body.is_fixed())?;
    Some(RapierParts {
        body: (handle, body.clone()),
        colliders: body
            .colliders()
            .iter()
            .filter_map(|collider| Some((*collider, colliders.colliders.get(*collider)?.clone())))
            .collect(),
    })
}

/// The Rapier state of fixed bodies just before each map-zone change inside the rollback window,
/// by proxy, oldest first, with the fixed time of the tick that made the change (`map_zones.rs`).
/// Snapshots copy no fixed body, so a restore to before a change writes back the state from the
/// first change after the snapshot. Entries leave with their proxy or once older than the window.
#[derive(Resource, Default)]
pub(crate) struct FixedBodyZoneChanges(HashMap<Entity, Vec<(Duration, RapierParts)>>);

/// Called by `map_zones.rs` just before it switches `proxy`'s fixed body on or off. Returns false
/// (and records nothing) for a proxy that has no fixed Rapier body.
pub(crate) fn remember_fixed_body_before_zone_change(world: &mut World, proxy: Entity) -> bool {
    let Some(parts) = fixed_body_parts(world, proxy) else {
        return false;
    };
    let clock = world.resource::<Time<Fixed>>();
    let now = clock.elapsed();
    let window = clock.timestep() * (crate::retired_bodies::ROLLBACK_WINDOW_TICKS as u32 + 1);
    let Some(mut changes) = world.get_resource_mut::<FixedBodyZoneChanges>() else {
        return true;
    };
    let entries = changes.0.entry(proxy).or_default();
    entries.retain(|(at, _)| *at + window >= now);
    entries.push((now, parts));
    true
}

/// Takes out every zone change made after `captured` (a snapshot's fixed time) and returns, per
/// proxy, the state from just before the first of them: the state the body had at the capture.
fn take_zone_changes_after(world: &mut World, captured: Duration) -> Vec<RapierParts> {
    let Some(mut changes) = world.get_resource_mut::<FixedBodyZoneChanges>() else {
        return Vec::new();
    };
    let mut before = Vec::new();
    for entries in changes.0.values_mut() {
        let Some(first_after) = entries.iter().position(|(at, _)| *at > captured) else {
            continue;
        };
        let mut later = entries.split_off(first_after);
        before.push(later.swap_remove(0).1);
    }
    changes.0.retain(|_, entries| !entries.is_empty());
    before
}

/// Captures the physics state, or says why that is not possible (no physics context yet).
pub fn capture_physics(world: &mut World) -> Result<PhysicsSnapshot, String> {
    let lists = body_lists(world)?;
    let mut contexts = world.query::<(
        &RapierContextSimulation,
        &RapierRigidBodySet,
        &RapierContextColliders,
        &RapierContextJoints,
    )>();
    let (simulation, bodies, colliders, joints) = contexts
        .single(world)
        .map_err(|error| format!("there is not exactly one Rapier context to capture: {error}"))?;
    let moving_bodies = lists
        .moving_bodies
        .iter()
        .filter_map(|handle| Some((*handle, bodies.bodies.get(*handle)?.clone())))
        .collect();
    let moving_colliders = lists
        .moving_colliders
        .iter()
        .filter_map(|handle| Some((*handle, colliders.colliders.get(*handle)?.clone())))
        .collect();
    let islands = simulation.islands.clone();
    let broad_phase = simulation.broad_phase.clone();
    let narrow_phase = simulation.narrow_phase.clone();
    let ccd_solver = simulation.ccd_solver.clone();
    let integration_parameters = simulation.integration_parameters;
    let joints = joints.clone();
    // Only moving proxies: a fixed body's pose never changes, so its `Transform` needs no rewind.
    let transforms = lists
        .moving_proxies
        .iter()
        .filter_map(|proxy| Some((*proxy, *world.get::<Transform>(*proxy)?)))
        .collect();
    let mut retired_query = world.query_filtered::<Entity, With<RetiredEntity>>();
    let retired: BTreeSet<Entity> = retired_query.iter(world).collect();
    let rng = world.get_resource::<SimulationRng>().cloned();
    let fixed_elapsed = world.resource::<Time<Fixed>>().elapsed();
    let module_state = capture_module_state(world);
    let requests = PendingMotion::capture(world);
    Ok(PhysicsSnapshot {
        moving_bodies,
        moving_colliders,
        islands,
        broad_phase,
        narrow_phase,
        ccd_solver,
        integration_parameters,
        joints,
        transforms,
        rng,
        fixed_elapsed,
        lists,
        retired,
        requests,
        module_state,
    })
}

/// The body entities, names and moving Rapier handles of one capture.
struct BodyLists {
    /// Game entities with a `PhysicsBody`.
    game_bodies: BTreeSet<Entity>,
    /// Entities with a Rapier `RigidBody` (the proxies).
    proxies: BTreeSet<Entity>,
    /// Names of both, for error messages after they are gone.
    names: BTreeMap<Entity, String>,
    /// Proxies of moving bodies.
    moving_proxies: Vec<Entity>,
    /// Their Rapier bodies.
    moving_bodies: Vec<RigidBodyHandle>,
    /// The colliders of those bodies.
    moving_colliders: Vec<ColliderHandle>,
}

/// The last capture's body lists and the [`BodyListVersion`] they were built at (decided
/// 2026-12-02, sharpened 2026-12-03, Dungeon-Crawler's mines in all twelve gate slots): a predicting
/// client captures every tick, and walking about 3000 bodies and proxies each time cost more than
/// the copy itself. While the version is unchanged the lists are shared; any change rebuilds them.
#[derive(Resource)]
struct BodyListCache {
    version: u64,
    lists: Arc<BodyLists>,
}

fn body_lists(world: &mut World) -> Result<Arc<BodyLists>, String> {
    // Without the bookkeeping (no `PhysicsPlugin`), every capture rebuilds.
    let version = world
        .get_resource::<BodyListVersion>()
        .map(|version| version.version);
    if let (Some(version), Some(cache)) = (version, world.get_resource::<BodyListCache>())
        && cache.version == version
    {
        return Ok(Arc::clone(&cache.lists));
    }
    let lists = Arc::new(build_body_lists(world)?);
    if let Some(version) = version {
        world.insert_resource(BodyListCache {
            version,
            lists: Arc::clone(&lists),
        });
    }
    Ok(lists)
}

fn build_body_lists(world: &mut World) -> Result<BodyLists, String> {
    let mut game_query = world.query_filtered::<Entity, With<PhysicsBody>>();
    let game_bodies: BTreeSet<Entity> = game_query.iter(world).collect();
    let mut proxy_query = world.query::<(Entity, &RigidBody)>();
    let proxy_kinds: Vec<(Entity, RigidBody)> = proxy_query
        .iter(world)
        .map(|(entity, kind)| (entity, *kind))
        .collect();
    let names: BTreeMap<Entity, String> = game_bodies
        .iter()
        .chain(proxy_kinds.iter().map(|(entity, _)| entity))
        .filter_map(|entity| Some((*entity, world.get::<Name>(*entity)?.as_str().to_string())))
        .collect();
    let moving_proxies: Vec<Entity> = proxy_kinds
        .iter()
        .filter(|(_, kind)| *kind != RigidBody::Fixed)
        .map(|(entity, _)| *entity)
        .collect();
    let mut contexts = world.query::<(&RapierRigidBodySet, &RapierContextColliders)>();
    let (bodies, _) = contexts
        .single(world)
        .map_err(|error| format!("there is not exactly one Rapier context to capture: {error}"))?;
    let mut moving_bodies = Vec::new();
    let mut moving_colliders = Vec::new();
    for proxy in &moving_proxies {
        let Some(handle) = bodies.entity2body().get(proxy).copied() else {
            continue;
        };
        let Some(body) = bodies.bodies.get(handle) else {
            continue;
        };
        moving_bodies.push(handle);
        moving_colliders.extend_from_slice(body.colliders());
    }
    Ok(BodyLists {
        game_bodies,
        proxies: proxy_kinds.into_iter().map(|(entity, _)| entity).collect(),
        names,
        moving_proxies,
        moving_bodies,
        moving_colliders,
    })
}

/// Rewinds the physics state to `snapshot`.
pub fn restore_physics(world: &mut World, snapshot: &PhysicsSnapshot) -> Result<(), RollbackError> {
    restore(world, snapshot, BroadPhaseRestore::Captured)
}

/// Whether a restore puts the captured broad phase back.
#[derive(Clone, Copy, PartialEq, Eq)]
enum BroadPhaseRestore {
    Captured,
    KeptAsIs,
}

/// Test hook, not for game code: [`restore_physics`] that keeps the present broad phase instead of
/// the captured one. `physics_snapshot_cost.rs` uses it to prove the broad phase is part of the
/// state a bit-exact replay needs (why every snapshot still copies it).
#[doc(hidden)]
pub fn restore_physics_keeping_broad_phase(
    world: &mut World,
    snapshot: &PhysicsSnapshot,
) -> Result<(), RollbackError> {
    restore(world, snapshot, BroadPhaseRestore::KeptAsIs)
}

fn restore(
    world: &mut World,
    snapshot: &PhysicsSnapshot,
    broad_phase: BroadPhaseRestore,
) -> Result<(), RollbackError> {
    let lists = &snapshot.lists;
    let mut game_query = world.query_filtered::<Entity, With<PhysicsBody>>();
    let game_now: BTreeSet<Entity> = game_query.iter(world).collect();
    let mut proxy_query = world.query_filtered::<Entity, With<RigidBody>>();
    let proxies_now: BTreeSet<Entity> = proxy_query.iter(world).collect();
    let missing: Vec<Entity> = lists
        .game_bodies
        .difference(&game_now)
        .chain(lists.proxies.difference(&proxies_now))
        .copied()
        .collect();
    if !missing.is_empty() {
        let mut names: Vec<String> = missing
            .iter()
            .map(|entity| {
                lists
                    .names
                    .get(entity)
                    .cloned()
                    .unwrap_or_else(|| format!("{entity}"))
            })
            .collect();
        names.sort();
        names.dedup();
        return Err(RollbackError::BodiesDespawned(names));
    }
    let missing_state = snapshot.module_state.despawned_entities(world);
    if !missing_state.is_empty() {
        return Err(RollbackError::StateEntitiesDespawned(missing_state));
    }
    let mut contexts = world.query::<&RapierContextSimulation>();
    if let Err(error) = contexts.single(world) {
        return Err(RollbackError::NoPhysicsContext(error.to_string()));
    }
    // Retired after the capture: bring them back. Their Rapier bodies come back below.
    let mut retired_query = world.query_filtered::<Entity, With<RetiredEntity>>();
    let unretired: Vec<Entity> = retired_query
        .iter(world)
        .filter(|entity| !snapshot.retired.contains(entity))
        .collect();
    for entity in &unretired {
        let mut entity_mut = world.entity_mut(*entity);
        entity_mut.remove::<RetiredEntity>();
        if entity_mut.contains::<Visibility>() {
            entity_mut.insert(Visibility::Inherited);
        }
    }
    // Spawned after the capture: their Rapier bodies go first (while Rapier's islands still know
    // them), then the entities (a proxy goes with its game entity; a proxy whose game entity is
    // already gone is removed itself).
    let late_proxies: Vec<Entity> = proxies_now.difference(&lists.proxies).copied().collect();
    remove_rapier_bodies_newest_first(world, &late_proxies);
    for entity in game_now.difference(&lists.game_bodies) {
        world.despawn(*entity);
    }
    for entity in late_proxies {
        if world.get_entity(entity).is_ok() {
            world.despawn(entity);
        }
    }
    let before_retirement: Vec<RapierParts> = world
        .get_resource_mut::<FixedBodiesBeforeRetirement>()
        .map(|mut kept| {
            unretired
                .iter()
                .filter_map(|entity| kept.0.remove(entity))
                .collect()
        })
        .unwrap_or_default();
    let mut fixed_before = before_retirement;
    fixed_before.extend(take_zone_changes_after(world, snapshot.fixed_elapsed));
    write_rapier_state(world, snapshot, &fixed_before, broad_phase);
    crate::map_zones::after_restore(world);
    // Rewind the fixed clock: a fresh clock with the same step, advanced to the captured time.
    // The time accumulated towards the next tick is real frame time, not simulation state, and
    // stays: dropping it made a client that corrects often run slow (and catch up in bursts), and
    // everything drawn between ticks jump.
    let timestep = world.resource::<Time<Fixed>>().timestep();
    let overstep = world.resource::<Time<Fixed>>().overstep();
    let mut clock = Time::<Fixed>::from_duration(timestep);
    clock.advance_by(snapshot.fixed_elapsed);
    clock.advance_by(Duration::ZERO);
    clock.accumulate_overstep(overstep);
    *world.resource_mut::<Time<Fixed>>() = clock;
    if let Some(rng) = &snapshot.rng {
        world.insert_resource(rng.clone());
    }
    // Without change detection: bevy_rapier reads a changed proxy pose as the game moving the body
    // and would write it into Rapier (waking it), which the run without a rewind never did.
    for (entity, transform) in &snapshot.transforms {
        if let Some(mut current) = world.get_mut::<Transform>(*entity) {
            *current.bypass_change_detection() = *transform;
        }
    }
    write_back_rapier_poses(world);
    restore_module_state(world, &snapshot.module_state);
    // Predicted spawns that were set aside when the snapshot was taken are set aside again.
    for entity in &snapshot.retired {
        if world
            .get_entity(*entity)
            .is_ok_and(|found| found.contains::<PredictedSpawn>())
        {
            set_aside(world, *entity);
        }
    }
    snapshot.requests.restore(world);
    sync_body_readouts(world);
    if let Some(mut restores) = world.get_resource_mut::<PhysicsRestores>() {
        restores.0 += 1;
    }
    Ok(())
}

/// How many restores this world has made. A restore can write a fixed body's colliders back (a map
/// zone or retirement change inside the window), so whoever keeps something about fixed colliders
/// between ticks (`intangibility.rs`) checks them all again when the count moves.
#[derive(Resource, Default)]
pub(crate) struct PhysicsRestores(pub(crate) u64);

/// Removes the Rapier bodies (and colliders) of `proxies`, in the reverse of the order Rapier
/// received them. Rapier reuses freed slots last-freed first, so the replay that spawns the same
/// bodies again gets the same slots, and so the same contact and broad-phase order. bevy_rapier's own
/// removal (when the proxy entity is despawned) then finds nothing left to remove.
fn remove_rapier_bodies_newest_first(world: &mut World, proxies: &[Entity]) {
    if proxies.is_empty() {
        return;
    }
    let insertion_order = world.get_resource::<BodyListVersion>();
    let mut ordered: Vec<(u64, Entity)> = proxies
        .iter()
        .map(|proxy| {
            let order = insertion_order
                .and_then(|version| version.insertion_order.get(proxy).copied())
                .unwrap_or(u64::MAX);
            (order, *proxy)
        })
        .collect();
    ordered.sort_by(|left, right| right.cmp(left));
    let mut contexts = world.query::<(
        &mut RapierContextSimulation,
        &mut RapierRigidBodySet,
        &mut RapierContextColliders,
        &mut RapierContextJoints,
    )>();
    let Ok((mut simulation, mut bodies, mut colliders, mut joints)) = contexts.single_mut(world)
    else {
        return;
    };
    let bodies = &mut *bodies;
    let joints = &mut *joints;
    for (_, proxy) in ordered {
        let Some(handle) = bodies.entity2body().get(&proxy).copied() else {
            continue;
        };
        bodies.bodies.remove(
            handle,
            &mut simulation.islands,
            &mut colliders.colliders,
            &mut joints.impulse_joints,
            &mut joints.multibody_joints,
            &mut bodies.soft_bodies,
            true,
        );
    }
    // The narrow and broad phases are replaced by the captured ones, which never held these
    // colliders: a removal notice would make the next step refit the broad-phase tree, which the
    // run without a rewind did not do.
    colliders.colliders.take_removed();
}

/// Writes the captured Rapier state back: moving bodies and their colliders one by one, fixed
/// bodies retired or switched by their map zone since the capture from their state before that,
/// and the simulation parts whole. Fixed bodies are not touched.
fn write_rapier_state(
    world: &mut World,
    snapshot: &PhysicsSnapshot,
    before_retirement: &[RapierParts],
    broad_phase: BroadPhaseRestore,
) {
    let mut contexts = world.query::<(
        &mut RapierContextSimulation,
        &mut RapierRigidBodySet,
        &mut RapierContextColliders,
        &mut RapierContextJoints,
    )>();
    let Ok((mut simulation, mut bodies, mut colliders, mut joints)) = contexts.single_mut(world)
    else {
        return;
    };
    let fixed_bodies = before_retirement.iter().map(|parts| &parts.body);
    for (handle, saved) in fixed_bodies.chain(&snapshot.moving_bodies) {
        // `get_mut` puts the body in rapier's modified list once and marks it so; the saved copy
        // carries the mark of capture time. Mark it again, or the next `get_mut` (bevy_rapier's
        // sync) lists it twice and rapier's step trips over the duplicate.
        if let Some(body) = bodies.bodies.get_mut(*handle) {
            *body = saved.clone();
            body.set_modified_flag();
        }
    }
    let fixed_colliders = before_retirement.iter().flat_map(|parts| &parts.colliders);
    for (handle, saved) in fixed_colliders.chain(&snapshot.moving_colliders) {
        // Same as bodies: a collider listed twice makes the broad phase insert its leaf twice.
        if let Some(collider) = colliders.colliders.get_mut(*handle) {
            *collider = saved.clone();
            collider.set_modified_flag();
        }
    }
    simulation.islands = snapshot.islands.clone();
    if broad_phase == BroadPhaseRestore::Captured {
        simulation.broad_phase = snapshot.broad_phase.clone();
    }
    simulation.narrow_phase = snapshot.narrow_phase.clone();
    simulation.ccd_solver = snapshot.ccd_solver.clone();
    simulation.integration_parameters = snapshot.integration_parameters;
    *joints = snapshot.joints.clone();
}

/// The motion requests waiting at capture time. A rewind must also take back requests made since,
/// or the replay would apply them early.
#[derive(Default)]
struct PendingMotion {
    teleports: Vec<(Entity, PhysicsTeleport)>,
    sets: Vec<(Entity, PhysicsVelocitySet)>,
    changes: Vec<(Entity, PhysicsVelocityChange)>,
}

impl PendingMotion {
    fn capture(world: &mut World) -> Self {
        Self {
            teleports: all_of(world),
            sets: all_of(world),
            changes: all_of(world),
        }
    }

    fn restore(&self, world: &mut World) {
        replace_all(world, &self.teleports);
        replace_all(world, &self.sets);
        replace_all(world, &self.changes);
    }
}

fn all_of<T: Component + Copy>(world: &mut World) -> Vec<(Entity, T)> {
    world
        .query::<(Entity, &T)>()
        .iter(world)
        .map(|(entity, value)| (entity, *value))
        .collect()
}

fn replace_all<T: Component + Copy>(world: &mut World, saved: &[(Entity, T)]) {
    for (entity, _) in all_of::<T>(world) {
        world.entity_mut(entity).remove::<T>();
    }
    for (entity, value) in saved {
        if let Ok(mut entity) = world.get_entity_mut(*entity) {
            entity.insert(*value);
        }
    }
}
