//! Map zones (contract `retreat_engine_api/src/map_zones.rs`, decided 2026-12-07, scaling plan S1):
//! applies [`ActiveMapZones`] to the entities tagged with a [`MapZone`].
//!
//! - **Physics:** a tagged *fixed* body whose zone is off has its Rapier body disabled (Rapier then
//!   takes its collider out of the broad and narrow phases at the next step) and its game entity
//!   carries [`OutOfPhysics`], which casts skip (`cast_index.rs`). Moving bodies are never switched:
//!   they are replicated and predicted, and a game moves them between zones itself.
//! - **Rollback:** every switch first records the fixed body's Rapier state
//!   (`physics_snapshot::remember_fixed_body_before_zone_change`), so a restore writes back the state
//!   it had at the snapshot; [`after_restore`] puts the markers back in line and the next apply runs
//!   in full.
//! - **Drawing:** a tagged entity whose zone is off carries [`HiddenByMapZone`]; after Bevy propagates
//!   visibility, [`keep_zone_hidden_entities_hidden`] holds it and its descendants hidden. The
//!   entity's own `Visibility` is never written, so a game's own show and hide (a prefab hiding the
//!   box it replaces) stays intact; when the zone is back, the `Visibility` is only marked changed
//!   so Bevy propagates it again.
//! - **Cost:** the apply is a full pass over tagged entities only when the active zones changed,
//!   a tagged entity or a Rapier body appeared, or a restore happened ([`MapZonesApplied`]).
//!   Otherwise it is one compare per tick.

use bevy::camera::visibility::VisibilitySystems;
use bevy::prelude::*;
use bevy_rapier3d::plugin::context::RapierRigidBodySet;
use bevy_rapier3d::prelude::{PhysicsSet, RapierRigidBodyHandle};
use retreat_engine_api::{
    ActiveMapZones, InputActionSystems, MapZone, MapZoneSystems, PhysicsBody, PhysicsBodyKind,
    PhysicsControlSystems, RetiredEntity,
};

use crate::command_script::CommandScriptSystems;
use crate::physics::PhysicsProxy;

/// On a tagged game entity whose fixed body is out of the physics world (its zone is off).
#[derive(Component, Debug, Clone, Copy, PartialEq, Eq)]
pub struct OutOfPhysics;

/// On a tagged entity that is not drawn because its zone is off.
#[derive(Component, Debug, Clone, Copy, PartialEq, Eq)]
pub struct HiddenByMapZone;

/// What the last full apply used, and whether something since needs another full pass.
#[derive(Resource, Default)]
pub(crate) struct MapZonesApplied {
    zones: Option<ActiveMapZones>,
    dirty: bool,
}

/// Adds the resource, the set order, the apply systems and the drawing rule. `PhysicsPlugin` calls it.
pub(crate) fn add_map_zones(app: &mut App) {
    app.init_resource::<ActiveMapZones>()
        .init_resource::<MapZonesApplied>()
        .add_observer(note_tagged_entity_added)
        .add_observer(note_rapier_body_added)
        .configure_sets(
            FixedUpdate,
            MapZoneSystems
                .after(CommandScriptSystems)
                .after(InputActionSystems)
                .before(PhysicsControlSystems),
        )
        .add_systems(
            FixedUpdate,
            (
                apply_map_zones_before_control
                    .after(MapZoneSystems)
                    .after(crate::physics::create_physics_proxies)
                    .before(PhysicsControlSystems),
                // Bodies created this tick reach Rapier in `SyncBackend`; switch them off before the
                // step that would first simulate them.
                apply_map_zones_to_new_bodies
                    .after(PhysicsSet::SyncBackend)
                    .before(PhysicsSet::StepSimulation),
            ),
        )
        .add_systems(
            PostUpdate,
            keep_zone_hidden_entities_hidden
                .after(VisibilitySystems::VisibilityPropagate)
                .before(VisibilitySystems::CheckVisibility),
        );
}

fn note_tagged_entity_added(_added: On<Add<MapZone>>, mut applied: ResMut<MapZonesApplied>) {
    applied.dirty = true;
}

fn note_rapier_body_added(
    _added: On<Add<RapierRigidBodyHandle>>,
    mut applied: ResMut<MapZonesApplied>,
) {
    applied.dirty = true;
}

fn apply_map_zones_before_control(world: &mut World) {
    apply_map_zones(world);
}

fn apply_map_zones_to_new_bodies(world: &mut World) {
    apply_map_zones(world);
}

/// Called by `restore_physics` after it wrote fixed bodies' Rapier state back: each tagged entity's
/// [`OutOfPhysics`] follows its Rapier body again, and the next apply runs in full.
pub(crate) fn after_restore(world: &mut World) {
    let tagged: Vec<(Entity, Entity, bool)> = world
        .query_filtered::<(Entity, &PhysicsProxy, Has<OutOfPhysics>), With<MapZone>>()
        .iter(world)
        .map(|(entity, proxy, out)| (entity, proxy.entity(), out))
        .collect();
    let enabled: Vec<(Entity, bool, bool)> = {
        let mut sets = world.query::<&RapierRigidBodySet>();
        let Ok(set) = sets.single(world) else {
            return;
        };
        tagged
            .iter()
            .filter_map(|(entity, proxy, out)| {
                let handle = set.entity2body().get(proxy)?;
                Some((*entity, set.bodies.get(*handle)?.is_enabled(), *out))
            })
            .collect()
    };
    for (entity, is_enabled, marked_out) in enabled {
        let retired = world.entity(entity).contains::<RetiredEntity>();
        if !is_enabled && !retired && !marked_out {
            world.entity_mut(entity).insert(OutOfPhysics);
        } else if is_enabled && marked_out {
            world.entity_mut(entity).remove::<OutOfPhysics>();
        }
    }
    world.resource_mut::<MapZonesApplied>().dirty = true;
}

/// One tagged entity as the apply sees it.
struct Tagged {
    entity: Entity,
    active: bool,
    hidden: bool,
    out: bool,
    /// The proxy of a fixed body that may be switched (not retired).
    fixed_proxy: Option<Entity>,
}

/// Switches tagged entities in and out of physics and drawing to match [`ActiveMapZones`].
pub(crate) fn apply_map_zones(world: &mut World) {
    let zones = world.resource::<ActiveMapZones>().clone();
    {
        let applied = world.resource::<MapZonesApplied>();
        if !applied.dirty && applied.zones.as_ref() == Some(&zones) {
            return;
        }
    }
    let tagged: Vec<Tagged> = world
        .query::<(
            Entity,
            &MapZone,
            Option<&PhysicsBody>,
            Option<&PhysicsProxy>,
            Has<RetiredEntity>,
            Has<HiddenByMapZone>,
            Has<OutOfPhysics>,
        )>()
        .iter(world)
        .map(|(entity, zone, body, proxy, retired, hidden, out)| Tagged {
            entity,
            active: zones.is_active(&zone.0),
            hidden,
            out,
            fixed_proxy: proxy
                .filter(|_| !retired)
                .filter(|_| body.is_some_and(|body| body.kind == PhysicsBodyKind::Fixed))
                .map(PhysicsProxy::entity),
        })
        .collect();
    for item in tagged {
        if item.active == item.hidden {
            set_drawn(world, item.entity, item.active);
        }
        if let Some(proxy) = item.fixed_proxy {
            switch_fixed_body(world, item.entity, proxy, item.active, item.out);
        }
    }
    let mut applied = world.resource_mut::<MapZonesApplied>();
    applied.zones = Some(zones);
    applied.dirty = false;
}

/// Shows or hides a tagged entity by its marker; showing marks its `Visibility` changed so Bevy
/// propagates it (and its descendants) again.
fn set_drawn(world: &mut World, entity: Entity, drawn: bool) {
    let mut entity_mut = world.entity_mut(entity);
    if drawn {
        entity_mut.remove::<HiddenByMapZone>();
        if let Some(mut visibility) = entity_mut.get_mut::<Visibility>() {
            visibility.set_changed();
        }
    } else {
        entity_mut.insert(HiddenByMapZone);
    }
}

/// Puts a fixed body in or out of Rapier's simulation when its state differs from `wanted`,
/// recording its state first for rollback. A body Rapier does not hold yet is left for the apply
/// after `SyncBackend`.
fn switch_fixed_body(world: &mut World, entity: Entity, proxy: Entity, wanted: bool, out: bool) {
    let is_enabled = {
        let mut sets = world.query::<&RapierRigidBodySet>();
        let Ok(set) = sets.single(world) else {
            return;
        };
        let Some(body) = set
            .entity2body()
            .get(&proxy)
            .and_then(|handle| set.bodies.get(*handle))
        else {
            return;
        };
        body.is_enabled()
    };
    if is_enabled != wanted {
        if !crate::physics_snapshot::remember_fixed_body_before_zone_change(world, proxy) {
            return;
        }
        let mut sets = world.query::<&mut RapierRigidBodySet>();
        if let Ok(mut set) = sets.single_mut(world)
            && let Some(handle) = set.entity2body().get(&proxy).copied()
            && let Some(body) = set.bodies.get_mut(handle)
        {
            body.set_enabled(wanted);
        }
    }
    if wanted && out {
        world.entity_mut(entity).remove::<OutOfPhysics>();
    } else if !wanted && !out {
        world.entity_mut(entity).insert(OutOfPhysics);
    }
}

/// After Bevy's visibility propagation: every entity [`HiddenByMapZone`] and everything below it is
/// held hidden. Runs for entities that were just hidden or whose inherited visibility Bevy
/// recomputed (their own `Visibility` changed); a child that changes later inherits the hidden
/// parent through Bevy's own propagation.
/// The entities [`keep_zone_hidden_entities_hidden`] starts from: hidden by their zone, and just
/// hidden or recomputed by Bevy this frame.
type NewlyShownRoots = (
    With<HiddenByMapZone>,
    Or<(Added<HiddenByMapZone>, Changed<InheritedVisibility>)>,
);

fn keep_zone_hidden_entities_hidden(
    mut queries: ParamSet<(
        Query<Entity, NewlyShownRoots>,
        Query<&mut InheritedVisibility>,
    )>,
    children: Query<&Children>,
) {
    let roots: Vec<Entity> = queries.p0().iter().collect();
    let mut inherited = queries.p1();
    for root in roots {
        let mut stack = vec![root];
        while let Some(entity) = stack.pop() {
            if let Ok(mut visibility) = inherited.get_mut(entity)
                && visibility.get()
            {
                *visibility = InheritedVisibility::HIDDEN;
            }
            if let Ok(below) = children.get(entity) {
                stack.extend(below.iter());
            }
        }
    }
}

/// Is this owner's fixed body out of the physics world by its zone? (Casts skip it.)
pub(crate) fn is_out_of_physics(owner: &EntityRef) -> bool {
    owner.contains::<OutOfPhysics>()
}
