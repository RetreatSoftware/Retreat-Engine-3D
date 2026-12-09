//! The bodies a cast can meet, kept between casts so a cast never walks every body of the world.
//!
//! Why (decided 2026-12-02, Dungeon-Crawler's mines in all twelve gate slots): a cast used to query
//! every `PhysicsBody` and look each one up in the physics body set. With about 1500 fixed map
//! pieces and several casts per walking character per tick, that walk was most of the server's
//! simulation time, and it grew with every static box a map added.
//!
//! What: [`CastIndex`] holds one entry per body that has a physics body: fixed bodies with their
//! pose (fixed bodies never move: `PhysicsTeleport` and velocities ignore them, and a
//! `PhysicsBody` is read once) in a grid of [`CAST_GRID_CELL`] metre columns on x and z, moving
//! bodies in a plain list (their pose is read from the body set at each cast). A cast asks only the
//! grid columns its swept box covers. Entries are added by [`index_new_bodies`] right after the
//! physics library creates the bodies (the same moment a body became castable before) and pruned
//! when proxies go away. Everything that can change between casts is checked per candidate when the
//! cast runs (entity alive, not retired, not intangible, not out of physics by its map zone, body
//! still in the body set), so a rewind, a map-zone switch, a retirement or an intangibility change
//! needs no index update.
//!
//! Results are unchanged: candidates are sorted by name and get the same exact test as before.

use bevy::platform::collections::{HashMap, HashSet};
use bevy::prelude::*;
use bevy_rapier3d::plugin::context::RapierRigidBodySet;
use bevy_rapier3d::rapier::math::Pose;
use bevy_rapier3d::rapier::parry::shape::SharedShape;
use retreat_engine_api::{Intangible, PhysicsBody, PhysicsBodyKind, PhysicsShape, RetiredEntity};

use crate::physics::{PhysicsProxy, PhysicsProxyOf};

/// Width of one grid column on x and z, in metres. About a room: a step or swing cast touches one
/// to four columns.
pub(crate) const CAST_GRID_CELL: f32 = 8.0;

/// A cast whose box covers more columns than this scans every fixed entry instead (a long ray
/// across the map); still no walk over the world's entities.
const MAX_CELLS_PER_CAST: usize = 256;

/// One indexed body.
#[derive(Clone)]
pub(crate) struct CastEntry {
    /// The game entity (owner of the `PhysicsBody`).
    pub entity: Entity,
    /// Its physics proxy.
    pub proxy: Entity,
    pub name: String,
    pub description: PhysicsBody,
    pub shape: SharedShape,
    /// Fixed bodies only: their pose (shape center) and bounding radius.
    pub pose: Pose,
    pub radius: f32,
}

/// The index (a resource, see the module docs).
#[derive(Resource, Default)]
pub(crate) struct CastIndex {
    /// Fixed bodies, in the order they were indexed; `None` once removed (indices stay valid
    /// until the next compaction).
    fixed: Vec<Option<CastEntry>>,
    /// How many of `fixed` are `None`.
    removed: usize,
    /// Grid column `(x, z)` to the fixed entries whose bounding sphere reaches into it.
    columns: HashMap<(i32, i32), Vec<usize>>,
    /// Fixed entries too large for columns ([`MAX_COLUMNS_PER_BODY`]): candidates of every cast.
    everywhere: Vec<usize>,
    /// Moving (dynamic and character) bodies.
    moving: Vec<CastEntry>,
    /// Name to the indices in `moving` of that name, in `moving` order (a lag-compensated cast
    /// finds a past body's entity by name without walking every moving body, scaling plan S5).
    moving_names: HashMap<String, Vec<usize>>,
    /// Proxies already indexed, so a body is never indexed twice.
    indexed: HashSet<Entity>,
    /// New proxies `(proxy, owner)` whose physics body may not exist yet.
    pending: Vec<(Entity, Entity)>,
}

/// A fixed body covering more columns than this is kept out of the grid (see `everywhere`).
const MAX_COLUMNS_PER_BODY: usize = 4096;

/// Removed fixed entries are compacted away once they are more than this many and more than the
/// live ones.
const COMPACT_AFTER_REMOVED: usize = 64;

/// The grid column holding `x` or `z`. Pure.
pub(crate) fn column_of(value: f32) -> i32 {
    (value / CAST_GRID_CELL).floor() as i32
}

/// The columns a box from `min` to `max` (x and z) covers, or `None` when they are more than
/// `limit`. Pure.
pub(crate) fn columns_covering(min: Vec3, max: Vec3, limit: usize) -> Option<Vec<(i32, i32)>> {
    let (x0, x1) = (column_of(min.x), column_of(max.x));
    let (z0, z1) = (column_of(min.z), column_of(max.z));
    let count = (i64::from(x1 - x0) + 1) * (i64::from(z1 - z0) + 1);
    if count > i64::try_from(limit).unwrap_or(i64::MAX) {
        return None;
    }
    let mut columns = Vec::with_capacity(count as usize);
    for x in x0..=x1 {
        for z in z0..=z1 {
            columns.push((x, z));
        }
    }
    Some(columns)
}

impl CastIndex {
    fn insert(&mut self, entry: CastEntry) {
        if !self.indexed.insert(entry.proxy) {
            return;
        }
        if entry.description.kind != PhysicsBodyKind::Fixed {
            self.moving_names
                .entry(entry.name.clone())
                .or_default()
                .push(self.moving.len());
            self.moving.push(entry);
            return;
        }
        let index = self.fixed.len();
        self.add_to_columns(index, &entry);
        self.fixed.push(Some(entry));
    }

    fn add_to_columns(&mut self, index: usize, entry: &CastEntry) {
        let center = entry.pose.translation;
        let reach = Vec3::splat(entry.radius);
        // A small box covers one to four columns, a city floor a few hundred (once); a body
        // larger than that is a candidate of every cast instead.
        match columns_covering(center - reach, center + reach, MAX_COLUMNS_PER_BODY) {
            Some(columns) => {
                for column in columns {
                    self.columns.entry(column).or_default().push(index);
                }
            }
            None => self.everywhere.push(index),
        }
    }

    /// Drops the entries of proxies that no longer exist.
    fn prune(&mut self, proxy_alive: impl Fn(Entity) -> bool) {
        let moving_before = self.moving.len();
        self.moving.retain(|entry| proxy_alive(entry.proxy));
        if self.moving.len() != moving_before {
            self.moving_names.clear();
            for (index, entry) in self.moving.iter().enumerate() {
                self.moving_names
                    .entry(entry.name.clone())
                    .or_default()
                    .push(index);
            }
        }
        self.pending.retain(|(proxy, _)| proxy_alive(*proxy));
        self.indexed.retain(|proxy| proxy_alive(*proxy));
        let mut gone = Vec::new();
        for (index, slot) in self.fixed.iter_mut().enumerate() {
            if slot.as_ref().is_some_and(|entry| !proxy_alive(entry.proxy)) {
                gone.push(index);
                *slot = None;
            }
        }
        if gone.is_empty() {
            return;
        }
        self.removed += gone.len();
        let live = self.fixed.len() - self.removed;
        if self.removed > COMPACT_AFTER_REMOVED && self.removed > live {
            self.compact();
            return;
        }
        for indices in self.columns.values_mut() {
            indices.retain(|index| gone.binary_search(index).is_err());
        }
        self.everywhere
            .retain(|index| gone.binary_search(index).is_err());
        self.columns.retain(|_, indices| !indices.is_empty());
    }

    /// Rebuilds the fixed entries and columns without the removed ones.
    fn compact(&mut self) {
        let live: Vec<CastEntry> = std::mem::take(&mut self.fixed)
            .into_iter()
            .flatten()
            .collect();
        self.columns.clear();
        self.everywhere.clear();
        self.removed = 0;
        for (index, entry) in live.into_iter().enumerate() {
            self.add_to_columns(index, &entry);
            self.fixed.push(Some(entry));
        }
    }

    /// The fixed entries whose columns the box from `min` to `max` covers (`None`: every one),
    /// each once, in index order.
    pub(crate) fn fixed_near(&self, near: Option<(Vec3, Vec3)>) -> Vec<&CastEntry> {
        let columns = near.and_then(|(min, max)| columns_covering(min, max, MAX_CELLS_PER_CAST));
        let Some(columns) = columns else {
            return self.fixed.iter().flatten().collect();
        };
        let mut indices: Vec<usize> = columns
            .iter()
            .filter_map(|column| self.columns.get(column))
            .flatten()
            .chain(&self.everywhere)
            .copied()
            .collect();
        indices.sort_unstable();
        indices.dedup();
        indices
            .into_iter()
            .filter_map(|index| self.fixed[index].as_ref())
            .collect()
    }

    pub(crate) fn moving(&self) -> &[CastEntry] {
        &self.moving
    }

    /// The moving entries named `name`, in `moving` order (a retired body and a new one may share
    /// a name for a moment).
    pub(crate) fn moving_named(&self, name: &str) -> impl Iterator<Item = &CastEntry> {
        self.moving_names
            .get(name)
            .into_iter()
            .flatten()
            .map(|index| &self.moving[*index])
    }
}

/// The radius of the smallest sphere around `shape`'s center that holds it. Pure.
pub(crate) fn bounding_radius(shape: PhysicsShape) -> f32 {
    match shape {
        PhysicsShape::Cuboid { half_extents } => half_extents.length(),
        PhysicsShape::Ball { radius } => radius,
        PhysicsShape::Capsule {
            half_height,
            radius,
        } => half_height + radius,
    }
}

/// The one mapping of a contract shape onto the physics library's geometry for casts; the
/// simulation's colliders come from `physics.rs::rapier_components`.
pub(crate) fn parry_shape(shape: PhysicsShape) -> SharedShape {
    match shape {
        PhysicsShape::Cuboid { half_extents } => {
            SharedShape::cuboid(half_extents.x, half_extents.y, half_extents.z)
        }
        PhysicsShape::Ball { radius } => SharedShape::ball(radius),
        PhysicsShape::Capsule {
            half_height,
            radius,
        } => SharedShape::capsule_y(half_height, radius),
    }
}

/// Queues the proxies made since the last run and indexes every queued one whose physics body
/// exists. Runs right after `PhysicsSet::SyncBackend` (where physics bodies are created); every
/// cast also indexes the queue first ([`index_pending_bodies`]), so a body is castable from the
/// moment it is in the body set, as before the index.
pub(crate) fn index_new_bodies(world: &mut World) {
    world.init_resource::<CastIndex>();
    let mut added = world.query_filtered::<(Entity, &PhysicsProxyOf), Added<PhysicsProxyOf>>();
    let added: Vec<(Entity, Entity)> = added
        .iter(world)
        .map(|(proxy, owner)| (proxy, owner.0))
        .collect();
    world.resource_mut::<CastIndex>().pending.extend(added);
    index_pending_bodies(world);
}

/// Indexes every queued proxy whose physics body exists; the others stay queued.
pub(crate) fn index_pending_bodies(world: &mut World) {
    let Some(mut index) = world.get_resource_mut::<CastIndex>() else {
        return;
    };
    if index.pending.is_empty() {
        return;
    }
    let pending = std::mem::take(&mut index.pending);
    let mut sets = world.query::<&RapierRigidBodySet>();
    let Ok(set) = sets.single(world) else {
        world.resource_mut::<CastIndex>().pending = pending;
        return;
    };
    let mut entries = Vec::new();
    let mut waiting = Vec::new();
    for (proxy, owner) in pending {
        let body = set
            .entity2body()
            .get(&proxy)
            .and_then(|handle| set.bodies.get(*handle));
        let Some(body) = body else {
            // Not created yet (or the proxy is gone; `prune_cast_index` drops it then).
            waiting.push((proxy, owner));
            continue;
        };
        let (Some(description), Some(name)) =
            (world.get::<PhysicsBody>(owner), world.get::<Name>(owner))
        else {
            continue;
        };
        let rotation = *body.rotation();
        let center = body.translation() + rotation * description.shape_offset;
        entries.push(CastEntry {
            entity: owner,
            proxy,
            name: name.as_str().to_string(),
            shape: parry_shape(description.shape),
            pose: Pose::from_parts(center, rotation),
            radius: bounding_radius(description.shape),
            description: description.clone(),
        });
    }
    let mut index = world.resource_mut::<CastIndex>();
    index.pending = waiting;
    for entry in entries {
        index.insert(entry);
    }
}

/// Drops the entries of despawned proxies (only when some were removed: memory, not
/// correctness, since every cast checks its candidates).
pub(crate) fn prune_cast_index(
    mut removed: RemovedComponents<PhysicsProxyOf>,
    index: Option<ResMut<CastIndex>>,
    proxies: Query<(), With<PhysicsProxyOf>>,
) {
    if removed.read().count() == 0 {
        return;
    }
    if let Some(mut index) = index {
        index.prune(|proxy| proxies.contains(proxy));
    }
}

/// Whether a candidate can be hit now: alive, not excluded, retired or intangible, and with its
/// physics body in the set. Checked at every cast (see the module docs).
pub(crate) fn is_castable(world: &World, entry: &CastEntry, exclude: &[Entity]) -> bool {
    if exclude.contains(&entry.entity) {
        return false;
    }
    let Ok(owner) = world.get_entity(entry.entity) else {
        return false;
    };
    if owner.contains::<RetiredEntity>()
        || owner.contains::<Intangible>()
        || crate::map_zones::is_out_of_physics(&owner)
    {
        return false;
    }
    owner
        .get::<PhysicsProxy>()
        .is_some_and(|proxy| proxy.entity() == entry.proxy)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixed_entry(index: u32, center: Vec3, half: f32) -> CastEntry {
        let shape = PhysicsShape::Cuboid {
            half_extents: Vec3::splat(half),
        };
        CastEntry {
            entity: Entity::from_raw_u32(index * 2 + 1).unwrap(),
            proxy: Entity::from_raw_u32(index * 2 + 2).unwrap(),
            name: format!("box_{index}"),
            description: PhysicsBody {
                kind: PhysicsBodyKind::Fixed,
                shape,
                shape_offset: Vec3::ZERO,
            },
            shape: parry_shape(shape),
            pose: Pose::from_parts(center, Quat::IDENTITY),
            radius: bounding_radius(shape),
        }
    }

    fn names(entries: Vec<&CastEntry>) -> Vec<String> {
        entries
            .into_iter()
            .map(|entry| entry.name.clone())
            .collect()
    }

    #[test]
    fn columns_cover_the_box_and_refuse_more_than_the_limit() {
        assert_eq!(column_of(0.0), 0);
        assert_eq!(column_of(-0.1), -1);
        assert_eq!(column_of(CAST_GRID_CELL), 1);
        let columns = columns_covering(Vec3::new(-1.0, 0.0, 1.0), Vec3::new(9.0, 5.0, 2.0), 10);
        assert_eq!(columns, Some(vec![(-1, 0), (0, 0), (1, 0)]));
        assert_eq!(
            columns_covering(Vec3::ZERO, Vec3::splat(100.0), 4),
            None,
            "13 x 13 columns are over the limit"
        );
        assert!(columns_covering(Vec3::ZERO, Vec3::ZERO, usize::MAX).is_some());
    }

    #[test]
    fn a_cast_box_gets_only_the_fixed_bodies_of_its_columns() {
        let mut index = CastIndex::default();
        index.insert(fixed_entry(0, Vec3::new(1.0, 0.0, 1.0), 0.5));
        index.insert(fixed_entry(1, Vec3::new(500.0, 0.0, 0.0), 0.5));
        index.insert(fixed_entry(2, Vec3::ZERO, 50_000.0));
        let near = Some((Vec3::new(0.0, 0.0, 0.0), Vec3::new(2.0, 1.0, 2.0)));
        assert_eq!(names(index.fixed_near(near)), ["box_0", "box_2"]);
        let far = Some((Vec3::new(499.0, 0.0, -1.0), Vec3::new(501.0, 1.0, 1.0)));
        assert_eq!(names(index.fixed_near(far)), ["box_1", "box_2"]);
        assert_eq!(index.fixed_near(None).len(), 3, "no box: every fixed body");
        let across = Some((
            Vec3::new(-1000.0, 0.0, -1000.0),
            Vec3::new(1000.0, 1.0, 1000.0),
        ));
        assert_eq!(
            index.fixed_near(across).len(),
            3,
            "a huge box scans every entry"
        );
    }

    #[test]
    fn a_body_is_indexed_once_and_pruned_entries_leave_every_column() {
        let mut index = CastIndex::default();
        let entry = fixed_entry(0, Vec3::ZERO, 20.0);
        let proxy = entry.proxy;
        index.insert(entry.clone());
        index.insert(entry);
        assert_eq!(index.fixed_near(None).len(), 1);
        index.prune(|alive| alive != proxy);
        assert!(index.fixed_near(None).is_empty());
        assert!(index.columns.is_empty(), "no column keeps a removed entry");
    }

    #[test]
    fn many_removals_compact_the_entries_and_keep_the_rest_findable() {
        let mut index = CastIndex::default();
        for number in 0..200 {
            index.insert(fixed_entry(
                number,
                Vec3::new(number as f32 * 3.0, 0.0, 0.0),
                0.5,
            ));
        }
        let kept: Vec<Entity> = (150..200)
            .map(|number| Entity::from_raw_u32(number * 2 + 2).unwrap())
            .collect();
        index.prune(|proxy| kept.contains(&proxy));
        assert_eq!(index.fixed.len(), 50, "compacted");
        assert_eq!(index.removed, 0);
        let near = Some((Vec3::new(597.0, 0.0, -1.0), Vec3::new(597.0, 1.0, 1.0)));
        assert_eq!(
            names(index.fixed_near(near)),
            ["box_198", "box_199"],
            "column 592..600 m"
        );
    }
}
