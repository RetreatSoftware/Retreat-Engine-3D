//! Hiding by marker, never by writing `Visibility` (decided 2026-12-09, Dungeon-Crawler's city boxes
//! drawn over the city art).
//!
//! An entity's own `Visibility` has one owner: the game code that shows or hides it (a prefab hides
//! the map box it replaces). Other reasons to hide something are markers that the engine applies
//! after Bevy's visibility propagation, so they never overwrite the owner's value and leave nothing
//! to restore:
//! - [`HiddenByMapZone`]: its map zone is off (`map_zones.rs`).
//! - [`HideVisuals`] (contract): a module or game hides it (a dead player, a far monster's shot, a
//!   map box another place's camera does not need).
//!
//! While an entity carries a marker it and everything below it are not drawn, whatever its own
//! `Visibility`. When the last marker goes, its own `Visibility` decides again. Before this, the
//! engine wrote `Visibility::Hidden` for `HideVisuals` and `Visibility::Inherited` on its removal, and
//! Dungeon-Crawler's mines view saved and restored `Visibility` values: a restore after a prefab had
//! hidden its box (art placed while the camera was elsewhere) showed every city box over its house.

use bevy::camera::visibility::VisibilitySystems;
use bevy::prelude::*;
use retreat_engine_api::HideVisuals;

use crate::map_zones::HiddenByMapZone;

/// Adds the observers and the drawing rule. Added by `PhysicsPlugin` (map zones) and `VisualsPlugin`
/// (`HideVisuals`); the first one adds it.
pub(crate) struct HiddenMarkersPlugin;

impl Plugin for HiddenMarkersPlugin {
    fn build(&self, app: &mut App) {
        app.add_observer(give_hidden_entity_a_visibility)
            .add_observer(recompute_when_visuals_shown_again)
            .add_systems(
                PostUpdate,
                keep_marked_entities_hidden
                    .after(VisibilitySystems::VisibilityPropagate)
                    .before(VisibilitySystems::CheckVisibility),
            );
    }
}

/// Adds [`HiddenMarkersPlugin`] once, whichever plugin asks first.
pub(crate) fn add_hidden_markers(app: &mut App) {
    if !app.is_plugin_added::<HiddenMarkersPlugin>() {
        app.add_plugins(HiddenMarkersPlugin);
    }
}

/// An entity hidden by `HideVisuals` needs Bevy's visibility components to be held hidden; one
/// without them gets the neutral `Visibility::Inherited` (not a hide: the marker hides it).
fn give_hidden_entity_a_visibility(added: On<Add<HideVisuals>>, mut commands: Commands) {
    commands
        .entity(added.entity)
        .insert_if_new(Visibility::Inherited);
}

/// `HideVisuals` is going: mark the entity's own `Visibility` changed so Bevy propagates it (and its
/// descendants) again. Its value is left as its owner set it.
fn recompute_when_visuals_shown_again(
    removed: On<Remove<HideVisuals>>,
    mut visibilities: Query<&mut Visibility>,
) {
    if let Ok(mut visibility) = visibilities.get_mut(removed.entity) {
        visibility.set_changed();
    }
}

/// The entities [`keep_marked_entities_hidden`] starts from: carrying a marker, and just marked or
/// recomputed by Bevy this frame.
type NewlyShownRoots = (
    Or<(With<HiddenByMapZone>, With<HideVisuals>)>,
    Or<(
        Added<HiddenByMapZone>,
        Added<HideVisuals>,
        Changed<InheritedVisibility>,
    )>,
);

/// After Bevy's visibility propagation: every marked entity and everything below it is held hidden.
/// Runs for entities that were just marked or whose inherited visibility Bevy recomputed (their own
/// `Visibility` changed); a child that changes later inherits the hidden parent through Bevy's own
/// propagation.
fn keep_marked_entities_hidden(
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
