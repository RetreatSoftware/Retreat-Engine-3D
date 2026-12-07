//! Map zones (decided 2026-12-07, scaling plan S1): static map pieces only where they are needed.
//!
//! A game tags its static map pieces (fixed `PhysicsBody` entities) and any drawn entity that
//! belongs to one place of the map with [`MapZone`]. The resource [`ActiveMapZones`] says which
//! zones this machine needs now. The engine knows no areas: it only applies the resource.
//!
//! - **A piece of an inactive zone is out of the physics world:** its Rapier body is disabled, so
//!   its collider leaves the broad and narrow phases (no step, cast or rollback snapshot pays for
//!   it), and casts never hit it. Its entity, `Name` and pose stay, so turning the zone on again
//!   brings the very same body back.
//! - **An entity of an inactive zone is not drawn** (with everything below it). The engine never
//!   writes its `Visibility` (a game's own show and hide stay its own): it holds the entity's
//!   inherited visibility hidden after Bevy propagates it, and asks Bevy to propagate again when the
//!   zone is back.
//! - **When it applies:** in every fixed tick, after the systems in [`MapZoneSystems`] (where a module
//!   decides the zones) and before [`crate::PhysicsControlSystems`] (character controllers cast
//!   against the floor), and again right after new bodies reach the physics world. A piece is
//!   therefore present in the very tick its zone turns on: a character teleported into a zone whose
//!   zone was turned on in the same tick lands on its floor.
//! - **Rollback stays exact:** the engine keeps each fixed body's Rapier state from before every
//!   change inside the rollback window, and a restore writes back the state each had at the
//!   snapshot; the replay then applies the zones again tick by tick.
//! - [`ActiveMapZones::All`] (the default) keeps every zone: a game that never sets the resource is
//!   unchanged. An untagged entity is never touched.

use std::collections::BTreeSet;

use bevy::prelude::*;

/// The zone (a place of the map, such as one area) a static map piece or a drawn entity belongs to.
/// Read when the engine applies [`ActiveMapZones`]; changing it later moves the entity to the new
/// zone at the next apply.
#[derive(Component, Clone, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct MapZone(pub String);

/// Which map zones this machine needs: [`ActiveMapZones::All`] (the default) or exactly the listed
/// ones. Decided by a module in [`MapZoneSystems`] each tick.
#[derive(Resource, Clone, Debug, Default, PartialEq, Eq)]
pub enum ActiveMapZones {
    /// Every zone is present.
    #[default]
    All,
    /// Only these zones are present; every other tagged entity is out of physics and not drawn.
    Only(BTreeSet<String>),
}

impl ActiveMapZones {
    /// Exactly these zones.
    pub fn only<I, S>(zones: I) -> Self
    where
        I: IntoIterator<Item = S>,
        S: Into<String>,
    {
        Self::Only(zones.into_iter().map(Into::into).collect())
    }

    /// Is `zone` present? Pure.
    pub fn is_active(&self, zone: &str) -> bool {
        match self {
            Self::All => true,
            Self::Only(zones) => zones.contains(zone),
        }
    }
}

/// The `FixedUpdate` set where a module decides [`ActiveMapZones`]: after the tick's commands and
/// input, before the engine applies them and before [`crate::PhysicsControlSystems`].
#[derive(SystemSet, Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct MapZoneSystems;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn all_keeps_every_zone_and_only_keeps_the_listed_ones() {
        assert!(ActiveMapZones::All.is_active("city"));
        let only = ActiveMapZones::only(["city", "dungeon_e1"]);
        assert!(only.is_active("city"));
        assert!(only.is_active("dungeon_e1"));
        assert!(!only.is_active("dungeon_e2"));
        assert!(!ActiveMapZones::only(Vec::<String>::new()).is_active("city"));
    }

    #[test]
    fn the_default_is_every_zone() {
        assert_eq!(ActiveMapZones::default(), ActiveMapZones::All);
    }
}
