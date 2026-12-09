//! Spatial grid for interest (scaling plan S4): which entities of one broadcast a client may see,
//! looked up by cells instead of testing every entity for every client.
//!
//! **The rule is unchanged:** the contract's pure `is_interesting` (zones, radius, hysteresis, no
//! viewer means no zoned entity) plus `NetPrivateTo` (only the owner) and `NetZoneWide` (no radius).
//! The grid only chooses *which* entities to test: every entity the rule could show is a candidate,
//! and every candidate is decided by `is_interesting` itself, so the audience is exactly the one of
//! the per-entity rule ([`audience_by_rule`], the oracle of the seeded property test).
//!
//! **Layout:** per zone, zoned entities sit in columns of `cell` metres on x and z (height is left
//! to the exact test). The cell is the farthest reach, `radius * (1 + INTEREST_HYSTERESIS)` (at least
//! [`MIN_INTEREST_CELL`]), so a viewer looks at the 3 x 3 columns around it plus one column of margin
//! for rounding (5 x 5). Zone-wide entities and, without a radius, every entity of the zone are in
//! the zone's list. Entities and viewers too far out or not finite (beyond [`GRID_LIMIT`]) and a
//! reach that is not finite fall back to testing the whole zone, so no number can hide an entity.
//!
//! Built once per broadcast ([`InterestGrid::build`]); a client's audience ([`InterestGrid::audience`])
//! costs the unzoned base (copied), its own private entities and the candidates near its viewer.

use std::collections::{BTreeMap, HashMap};

use bevy::prelude::*;
use retreat_engine_api::{INTEREST_HYSTERESIS, is_interesting};

use super::transport::ConnectionId;

/// The smallest column (metres): a radius of zero or close to it must not make cells of no size.
pub const MIN_INTEREST_CELL: f32 = 1.0;
/// Coordinates beyond this (metres, on x or z) or not finite are not put in columns: an `f32` that
/// large rounds by more than a column, so such entities are always tested.
pub const GRID_LIMIT: f32 = 1.0e6;
/// Columns a viewer may look at per axis before it tests the whole zone instead (never reached
/// with the cell equal to the reach; guards against a reach that is not finite).
const MAX_COLUMNS_PER_AXIS: i64 = 8;

/// One entity of a broadcast, as interest sees it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct InterestEntity<'a> {
    /// Only this client may see it (`NetPrivateTo`).
    pub private: Option<ConnectionId>,
    /// Zone, position and whether the whole zone sees it (`NetZoneWide`); `None`: unzoned.
    pub zoned: Option<(&'a str, Vec3, bool)>,
}

/// What one client may see of a broadcast: one flag per entity (in the order given to
/// [`InterestGrid::build`]) and the zoned entities among them (its `seen` set next time).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct InterestAudience {
    pub visible: Vec<bool>,
    pub zoned_visible: Vec<usize>,
}

/// The entities of one zone.
#[derive(Default)]
struct ZoneCells {
    /// Entities the radius does not limit here (zone-wide ones, or all of them without a radius).
    everywhere: Vec<usize>,
    /// Entities limited by the radius, by column (x, z).
    columns: HashMap<(i32, i32), Vec<usize>>,
    /// Entities limited by the radius but beyond [`GRID_LIMIT`] or not finite: always tested.
    outside: Vec<usize>,
    /// Every entity limited by the radius (the fallback when columns cannot be used).
    limited: Vec<usize>,
}

/// The interest grid of one broadcast. See the module docs.
pub struct InterestGrid<'a> {
    entities: &'a [InterestEntity<'a>],
    radius: Option<f32>,
    cell: f32,
    zones: HashMap<&'a str, ZoneCells>,
    /// Unzoned entities that are not private: every client sees them.
    base: Vec<bool>,
    /// Private entities by owner.
    private: BTreeMap<ConnectionId, Vec<usize>>,
}

/// The column of a coordinate, or `None` beyond [`GRID_LIMIT`] or not finite.
fn column_of(value: f32, cell: f32) -> Option<i32> {
    if !value.is_finite() || value.abs() > GRID_LIMIT {
        return None;
    }
    Some((value / cell).floor() as i32)
}

impl<'a> InterestGrid<'a> {
    /// Sorts the entities of a broadcast into zones and columns for `radius`
    /// (`NetInterestRadius`).
    pub fn build(entities: &'a [InterestEntity<'a>], radius: Option<f32>) -> Self {
        let reach = radius.map_or(0.0, |radius| radius.abs() * (1.0 + INTEREST_HYSTERESIS));
        let cell = reach.max(MIN_INTEREST_CELL);
        let mut zones: HashMap<&'a str, ZoneCells> = HashMap::new();
        let mut base = vec![false; entities.len()];
        let mut private: BTreeMap<ConnectionId, Vec<usize>> = BTreeMap::new();
        for (index, entity) in entities.iter().enumerate() {
            if let Some(owner) = entity.private {
                private.entry(owner).or_default().push(index);
            }
            let Some((zone, position, zone_wide)) = entity.zoned else {
                base[index] = entity.private.is_none();
                continue;
            };
            let cells = zones.entry(zone).or_default();
            if zone_wide || radius.is_none() {
                cells.everywhere.push(index);
                continue;
            }
            cells.limited.push(index);
            match (column_of(position.x, cell), column_of(position.z, cell)) {
                (Some(x), Some(z)) => cells.columns.entry((x, z)).or_default().push(index),
                _ => cells.outside.push(index),
            }
        }
        Self {
            entities,
            radius,
            cell,
            zones,
            base,
            private,
        }
    }

    /// What client `id`, whose viewer is `viewer` (zone and position; `None` without one), may see.
    /// `was_seen(index)`: the client got that zoned entity last time (hysteresis).
    pub fn audience(
        &self,
        id: ConnectionId,
        viewer: Option<(&str, Vec3)>,
        was_seen: impl Fn(usize) -> bool,
    ) -> InterestAudience {
        let mut audience = InterestAudience {
            visible: self.base.clone(),
            zoned_visible: Vec::new(),
        };
        let decide = |index: usize, audience: &mut InterestAudience| {
            let entity = &self.entities[index];
            if entity.private.is_some_and(|owner| owner != id) || audience.visible[index] {
                return;
            }
            let Some((zone, position, zone_wide)) = entity.zoned else {
                audience.visible[index] = true;
                return;
            };
            let radius = if zone_wide { None } else { self.radius };
            if is_interesting(Some((zone, position)), viewer, radius, was_seen(index)) {
                audience.visible[index] = true;
                audience.zoned_visible.push(index);
            }
        };
        for index in self.private.get(&id).into_iter().flatten() {
            decide(*index, &mut audience);
        }
        let Some((viewer_zone, viewer_position)) = viewer else {
            return audience;
        };
        let Some(cells) = self.zones.get(viewer_zone) else {
            return audience;
        };
        for index in &cells.everywhere {
            decide(*index, &mut audience);
        }
        match self.columns_around(viewer_position) {
            Some((xs, zs)) => {
                for x in xs.0..=xs.1 {
                    for z in zs.0..=zs.1 {
                        for index in cells.columns.get(&(x, z)).into_iter().flatten() {
                            decide(*index, &mut audience);
                        }
                    }
                }
                for index in &cells.outside {
                    decide(*index, &mut audience);
                }
            }
            None => {
                for index in &cells.limited {
                    decide(*index, &mut audience);
                }
            }
        }
        audience.zoned_visible.sort_unstable();
        audience
    }

    /// The columns (x range, z range, inclusive) that can hold an entity within reach of a viewer
    /// at `position`, with one column of margin each way; `None` when they cannot be used (the
    /// viewer beyond [`GRID_LIMIT`], or more than [`MAX_COLUMNS_PER_AXIS`] per axis).
    fn columns_around(&self, position: Vec3) -> Option<((i32, i32), (i32, i32))> {
        let reach = self.cell;
        let range = |value: f32| -> Option<(i32, i32)> {
            let low = column_of(value - reach, self.cell)?.checked_sub(1)?;
            let high = column_of(value + reach, self.cell)?.checked_add(1)?;
            (i64::from(high) - i64::from(low) < MAX_COLUMNS_PER_AXIS).then_some((low, high))
        };
        Some((range(position.x)?, range(position.z)?))
    }
}

/// The per-entity rule the grid replaces (before scaling plan S4): every entity tested for the
/// client. The oracle of the property test and the "before" of the measurement.
pub fn audience_by_rule(
    entities: &[InterestEntity],
    radius: Option<f32>,
    id: ConnectionId,
    viewer: Option<(&str, Vec3)>,
    was_seen: impl Fn(usize) -> bool,
) -> InterestAudience {
    let mut zoned_visible = Vec::new();
    let visible = entities
        .iter()
        .enumerate()
        .map(|(index, entity)| {
            if entity.private.is_some_and(|owner| owner != id) {
                return false;
            }
            let Some((zone, position, zone_wide)) = entity.zoned else {
                return true;
            };
            let radius = if zone_wide { None } else { radius };
            let shown = is_interesting(Some((zone, position)), viewer, radius, was_seen(index));
            if shown {
                zoned_visible.push(index);
            }
            shown
        })
        .collect();
    InterestAudience {
        visible,
        zoned_visible,
    }
}

#[cfg(test)]
mod tests;
