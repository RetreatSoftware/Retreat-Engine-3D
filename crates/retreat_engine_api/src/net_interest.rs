//! Interest filtering (crawler plan CE3): which replicated entities the server sends to which client.
//!
//! A world can hold several places far apart (a city and dungeons in one physics world). A client
//! needs only what is near its own character, in the same place. The server reads three things, all
//! on the server only (none of them is replicated):
//!
//! - [`NetInterestZone`] on a replicated entity: the place it is in (an area id). An entity without
//!   one is sent to everybody (a match entity, an account session, items without a place).
//! - [`NetViewer`] on a client's own character: where that client looks from (its zone and its
//!   `Transform`). A client without a viewer (a login screen) gets no zoned entity.
//! - [`NetInterestRadius`]: how far a viewer sees inside its zone (`None`: the whole zone).
//! - [`NetZoneWide`] on a zoned entity: every viewer of the zone gets it, the radius does not apply
//!   (crawler phase 4: the announced entrance portal and the kill reveal on the minimap).
//!
//! The rule is the pure [`is_interesting`]; the server applies it per client, together with
//! [`crate::NetPrivateTo`], to bodies and module states alike (an entity's module states follow
//! its zone). An entity that leaves a client's interest is removed from that client by the next
//! state (the engine sends a full state when anything disappears) and created again when it comes
//! back. A small margin ([`INTEREST_HYSTERESIS`]) keeps an entity at the edge from flickering.
//!
//! Which module sets zones and viewers is the game's choice (the crawler: the `areas` module).

use bevy::prelude::*;
use serde::{Deserialize, Serialize};

/// On a replicated entity, on the server: the place (zone) it is in. See the module docs.
#[derive(Component, Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct NetInterestZone(pub String);

/// On a client's own character, on the server: that client sees from here. See the module docs.
#[derive(Component, Clone, Copy, Debug, PartialEq, Eq)]
pub struct NetViewer {
    pub client_id: u32,
}

/// On a zoned entity, on the server: every viewer in its zone gets it, however far
/// ([`NetInterestRadius`] is ignored for it). For the few things a whole place must know about (an
/// announced portal, a kill reveal on the minimap); not replicated.
#[derive(Component, Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct NetZoneWide;

/// How far (metres, horizontal and vertical together) a viewer sees zoned entities in its own zone;
/// `None` (the default): the whole zone.
#[derive(Resource, Clone, Copy, Debug, Default, PartialEq)]
pub struct NetInterestRadius(pub Option<f32>);

/// An entity a client already sees stays seen until this fraction beyond the radius (no flicker at
/// the edge).
pub const INTEREST_HYSTERESIS: f32 = 0.1;

/// Whether a client whose viewer is `viewer` (zone and position; `None` without a viewer) should get
/// an entity in `entity` (zone and position; `None` when it has no zone). `already_seen`: the client
/// got it in the last state (it then stays a little longer, see [`INTEREST_HYSTERESIS`]).
pub fn is_interesting(
    entity: Option<(&str, Vec3)>,
    viewer: Option<(&str, Vec3)>,
    radius: Option<f32>,
    already_seen: bool,
) -> bool {
    let Some((zone, position)) = entity else {
        return true;
    };
    let Some((viewer_zone, viewer_position)) = viewer else {
        return false;
    };
    if zone != viewer_zone {
        return false;
    }
    match radius {
        None => true,
        Some(radius) => {
            let reach = if already_seen {
                radius * (1.0 + INTEREST_HYSTERESIS)
            } else {
                radius
            };
            position.distance(viewer_position) <= reach
        }
    }
}

/// On a replicated entity whose state only the server can know (an AI-driven monster): clients never
/// predict it and never correct for it, they take the server's newest values as they arrive. A
/// shared state (registered by [`crate::add_net_contract`]), so a client that creates the entity
/// knows it. Without it, every turn of a server-driven character would make every client rewind.
#[derive(Component, Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct NetServerDriven;

impl crate::NetState for NetServerDriven {
    const ID: &'static str = "net.server_driven";
}

#[cfg(test)]
mod tests {
    use super::*;

    const HERE: Vec3 = Vec3::ZERO;

    #[test]
    fn unzoned_entities_reach_everyone_and_zoned_ones_need_a_viewer_in_their_zone() {
        assert!(is_interesting(None, None, Some(5.0), false));
        assert!(!is_interesting(Some(("city", HERE)), None, None, false));
        assert!(!is_interesting(
            Some(("city", HERE)),
            Some(("dungeon", HERE)),
            None,
            false
        ));
        assert!(is_interesting(
            Some(("city", Vec3::X * 1000.0)),
            Some(("city", HERE)),
            None,
            false
        ));
    }

    #[test]
    fn the_radius_limits_and_a_seen_entity_stays_a_little_longer() {
        let at = |x: f32| Some(("city", Vec3::X * x));
        let viewer = Some(("city", HERE));
        assert!(is_interesting(at(10.0), viewer, Some(10.0), false));
        assert!(!is_interesting(at(10.5), viewer, Some(10.0), false));
        assert!(is_interesting(at(10.5), viewer, Some(10.0), true));
        assert!(!is_interesting(at(11.5), viewer, Some(10.0), true));
    }
}
