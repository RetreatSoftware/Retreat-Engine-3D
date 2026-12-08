//! Art zones (decided 2026-12-07, scaling plan S2): a client loads the art of a place when it needs
//! it and frees the art no shown place uses.
//!
//! A game registers each zone's art with the engine (a place hook and a freed hook,
//! `retreat_engine::AppArtZoneExt::register_art_zone`); this contract is what a module needs to
//! decide which zones are wanted. The engine knows no areas.
//!
//! - [`WantedArtZones`]: which zones this machine wants drawn now (a module decides, in
//!   [`ArtZoneSystems`]). A wanted zone that is not placed is placed (its art starts loading in the
//!   background); a placed zone that is no longer wanted is freed: every entity the place hook made is
//!   despawned with its children, so its meshes, materials, textures and sounds are dropped once
//!   nothing else holds them. [`WantedArtZones::All`] (the default) keeps every registered zone placed:
//!   a game that never sets it behaves as before.
//! - [`RequiredArtZones`]: zones the player must not act in before their art is drawn (the zone the
//!   own character stands in). While one of them is not ready, the engine shows a loading screen, runs
//!   and holds no input action, and holds a running command script (no tick), so nobody walks in a world
//!   that is not drawn yet. Empty by default (no hold).
//! - [`ArtZone`]: marks a root entity as art of a zone. The engine tags what a place hook spawns; a
//!   game tags art it places later with `retreat_engine::place_in_art_zone`.
//!
//! A machine that never draws (`NothingDrawn`: servers, bots) places no zone and never holds.

use std::collections::BTreeSet;

use bevy::prelude::*;

/// A root entity that belongs to an art zone: despawned (with its children) when the zone is freed.
#[derive(Component, Clone, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct ArtZone(pub String);

/// Which art zones this machine wants placed: every registered zone (the default) or exactly the
/// listed ones. Set by a module in [`ArtZoneSystems`].
#[derive(Resource, Clone, Debug, Default, PartialEq, Eq)]
pub enum WantedArtZones {
    /// Every registered zone stays placed.
    #[default]
    All,
    /// Only these zones are placed; every other placed zone is freed.
    Only(BTreeSet<String>),
}

impl WantedArtZones {
    /// Exactly these zones.
    pub fn only<I, S>(zones: I) -> Self
    where
        I: IntoIterator<Item = S>,
        S: Into<String>,
    {
        Self::Only(zones.into_iter().map(Into::into).collect())
    }

    /// Is `zone` wanted? Pure.
    pub fn is_wanted(&self, zone: &str) -> bool {
        match self {
            Self::All => true,
            Self::Only(zones) => zones.contains(zone),
        }
    }
}

/// The zones whose art must be ready before the player may act (see the module docs). A zone with no
/// registered art counts as ready.
#[derive(Resource, Clone, Debug, Default, PartialEq, Eq)]
pub struct RequiredArtZones(pub BTreeSet<String>);

/// The `Update` set where a module decides [`WantedArtZones`] and [`RequiredArtZones`]; the engine
/// places, frees and holds right after it.
#[derive(SystemSet, Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct ArtZoneSystems;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn all_wants_every_zone_and_only_wants_the_listed_ones() {
        assert!(WantedArtZones::All.is_wanted("city"));
        let only = WantedArtZones::only(["city", "dungeon_e1"]);
        assert!(only.is_wanted("city"));
        assert!(only.is_wanted("dungeon_e1"));
        assert!(!only.is_wanted("dungeon_e2"));
        assert!(!WantedArtZones::only(Vec::<String>::new()).is_wanted("city"));
    }
}
