//! Art zones (decided 2026-12-07, scaling plan S2; contract `retreat_engine_api/src/art_zones.rs`):
//! the art of a place is loaded when it is wanted and freed when it is not.
//!
//! - **Registration:** a game registers each zone once with [`AppArtZoneExt::register_art_zone`]: a
//!   place hook (spawns the zone's art, usually background prefabs and lights) and a freed hook (the
//!   game forgets what it kept about the zone's art). The engine tags every parentless named entity the
//!   place hook spawns with `ArtZone(<zone>)`; art a game places later goes through [`place_in_art_zone`].
//! - **Streaming** (`stream_art_zones`, `Update`, after `ArtZoneSystems`): the pure [`plan_art_zones`]
//!   decides from what is placed, `WantedArtZones`, `RequiredArtZones` (always wanted) and
//!   [`KeptArtZones`] (scripts) which zones to place and which to free. Freeing despawns every entity of
//!   the zone with its children (prefabs still loading included), shows again a box a prefab had hidden,
//!   then runs the freed hook; the assets go when nothing holds them any more.
//! - **The loading hold** (`update_art_loading_hold`): while a zone of `RequiredArtZones` is not ready
//!   ([`ArtZoneStatus`], the pure [`hold_needed`]), the resource [`ArtLoadingHold`] exists: a full-screen
//!   loading screen is drawn, no input action runs or is held (`input_actions.rs`), and one piece of
//!   `PendingCommandWork` holds a running script without ticks. **Why a client-side hold and not a
//!   server wait (decided 2026-12-07):** the server is authoritative and never waits for a client's art;
//!   a player whose art is not drawn yet sees a loading screen and cannot act, and preloading the
//!   destination near a portal makes the wait usually zero.
//! - A machine that never draws (`NothingDrawn`) places nothing and never holds.
//!
//! Commands: `art_zone.keep <zone>` (placed even when not wanted, until released), `art_zone.release
//! <zone>`, `art_zone.status`, `assert.art_zone <zone> <unplaced|loading|ready>`,
//! `assert.art_loading_hold <on|off>`.

use std::collections::{BTreeMap, BTreeSet, HashSet};

use bevy::prelude::*;
use retreat_engine_api::{
    AppCommandExt, ArtZone, ArtZoneSystems, CommandArgs, CommandOutcome, CommandResult,
    RequiredArtZones, WantedArtZones,
};

use crate::PendingCommandWork;
use crate::prefab::{PrefabInstance, PrefabState, forget_prefab};

/// Places a zone's art: called with the world and the zone id.
pub type ArtZonePlace = fn(&mut World, &str);
/// Called after a zone's art was despawned, with the world and the zone id.
pub type ArtZoneFreed = fn(&mut World, &str);

/// Name of the loading screen's root node.
pub const ART_LOADING_SCREEN_NAME: &str = "art_loading_screen";

// The loading screen's color (opaque: nothing undrawn shows through), text color and size are
// the contract's `UiTheme::loading`.

/// One registered zone.
struct RegisteredArtZone {
    place: ArtZonePlace,
    freed: ArtZoneFreed,
    placed: bool,
}

/// Every registered art zone, by id.
#[derive(Resource, Default)]
pub struct ArtZoneRegistry {
    zones: BTreeMap<String, RegisteredArtZone>,
}

impl ArtZoneRegistry {
    /// The registered zone ids, sorted.
    pub fn zone_ids(&self) -> Vec<String> {
        self.zones.keys().cloned().collect()
    }

    /// Is `zone` registered?
    pub fn is_registered(&self, zone: &str) -> bool {
        self.zones.contains_key(zone)
    }
}

/// Zones a script keeps placed whatever `WantedArtZones` says (`art_zone.keep`).
#[derive(Resource, Debug, Default, Clone, PartialEq, Eq)]
pub struct KeptArtZones(pub BTreeSet<String>);

/// Present while a required zone's art is not ready (see the module docs).
#[derive(Resource, Debug, Default)]
pub struct ArtLoadingHold;

/// Whether the hold started a piece of `PendingCommandWork` that it must finish.
#[derive(Resource, Debug, Default)]
struct ArtHoldWork {
    holding: bool,
}

/// Where a zone's art is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ArtZoneStatus {
    /// Not placed (not wanted, not registered here, or a machine that never draws).
    Unplaced,
    /// Placed, and some of its prefabs are still loading.
    Loading,
    /// Placed and every prefab shown (or missing).
    Ready,
}

impl ArtZoneStatus {
    fn word(self) -> &'static str {
        match self {
            ArtZoneStatus::Unplaced => "unplaced",
            ArtZoneStatus::Loading => "loading",
            ArtZoneStatus::Ready => "ready",
        }
    }
}

/// Which zones to place and which to free.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct ArtZonePlan {
    pub place: Vec<String>,
    pub free: Vec<String>,
}

/// The zones to place (wanted, required or kept, and not placed) and to free (placed and none of
/// those), each in zone order. Pure.
pub fn plan_art_zones(
    zones: &[(String, bool)],
    wanted: &WantedArtZones,
    required: &RequiredArtZones,
    kept: &KeptArtZones,
) -> ArtZonePlan {
    let mut plan = ArtZonePlan::default();
    for (zone, placed) in zones {
        let want = wanted.is_wanted(zone) || required.0.contains(zone) || kept.0.contains(zone);
        if want && !placed {
            plan.place.push(zone.clone());
        } else if !want && *placed {
            plan.free.push(zone.clone());
        }
    }
    plan
}

/// Must the player wait? True when a required zone is registered and not ready. Pure.
pub fn hold_needed(
    required: &RequiredArtZones,
    registered: impl Fn(&str) -> bool,
    status: impl Fn(&str) -> ArtZoneStatus,
) -> bool {
    required
        .0
        .iter()
        .any(|zone| registered(zone) && status(zone) != ArtZoneStatus::Ready)
}

/// Registers art zones.
pub trait AppArtZoneExt {
    /// Registers `zone`: `place` spawns its art, `freed` runs after it was despawned. Registering a
    /// zone twice panics naming it.
    fn register_art_zone(
        &mut self,
        zone: &str,
        place: ArtZonePlace,
        freed: ArtZoneFreed,
    ) -> &mut Self;
}

impl AppArtZoneExt for App {
    fn register_art_zone(
        &mut self,
        zone: &str,
        place: ArtZonePlace,
        freed: ArtZoneFreed,
    ) -> &mut Self {
        let mut registry = self.world_mut().get_resource_or_init::<ArtZoneRegistry>();
        let previous = registry.zones.insert(
            zone.to_string(),
            RegisteredArtZone {
                place,
                freed,
                placed: false,
            },
        );
        assert!(
            previous.is_none(),
            "art zone `{zone}` is registered twice; register each zone once (register_art_zone)"
        );
        self
    }
}

/// Runs `place` and tags every parentless named entity it spawned with `ArtZone(<zone>)`, so freeing
/// the zone despawns it. For art of a zone placed after its place hook (art over an entity that
/// appears later).
pub fn place_in_art_zone(world: &mut World, zone: &str, place: impl FnOnce(&mut World)) {
    let before = root_named_entities(world);
    place(world);
    let new: Vec<Entity> = root_named_entities(world)
        .into_iter()
        .filter(|entity| !before.contains(entity))
        .collect();
    for entity in new {
        if world.get::<ArtZone>(entity).is_none() {
            world.entity_mut(entity).insert(ArtZone(zone.to_string()));
        }
    }
}

fn root_named_entities(world: &mut World) -> HashSet<Entity> {
    world
        .query_filtered::<Entity, (With<Name>, Without<ChildOf>)>()
        .iter(world)
        .collect()
}

/// Where `zone`'s art is on this machine.
pub fn art_zone_status(world: &mut World, zone: &str) -> ArtZoneStatus {
    let placed = world
        .get_resource::<ArtZoneRegistry>()
        .and_then(|registry| registry.zones.get(zone))
        .is_some_and(|entry| entry.placed);
    if !placed {
        return ArtZoneStatus::Unplaced;
    }
    let loading = world
        .query::<(&ArtZone, &PrefabInstance)>()
        .iter(world)
        .any(|(art, prefab)| art.0 == zone && prefab.state == PrefabState::Loading);
    if loading {
        ArtZoneStatus::Loading
    } else {
        ArtZoneStatus::Ready
    }
}

/// Art zone streaming and the loading hold (part of `RetreatEnginePlugin`; tests add it alone).
pub struct ArtZonesPlugin;

impl Plugin for ArtZonesPlugin {
    fn build(&self, app: &mut App) {
        crate::ui_theme::ensure_ui_theme(app);
        app.init_resource::<ArtZoneRegistry>()
            .init_resource::<WantedArtZones>()
            .init_resource::<RequiredArtZones>()
            .init_resource::<KeptArtZones>()
            .init_resource::<ArtHoldWork>()
            .add_systems(
                Update,
                (stream_art_zones, update_art_loading_hold)
                    .chain()
                    .after(ArtZoneSystems),
            )
            .register_command(
                "art_zone.keep",
                "art_zone.keep <zone>",
                art_zone_keep_command,
            )
            .register_command(
                "art_zone.release",
                "art_zone.release <zone>",
                art_zone_release_command,
            )
            .register_command(
                "art_zone.status",
                "art_zone.status",
                art_zone_status_command,
            )
            .register_command(
                "assert.art_zone",
                "assert.art_zone <zone> <unplaced|loading|ready>",
                assert_art_zone_command,
            )
            .register_command(
                "assert.art_loading_hold",
                "assert.art_loading_hold <on|off>",
                assert_art_loading_hold_command,
            );
    }
}

/// Places and frees zones by [`plan_art_zones`].
fn stream_art_zones(world: &mut World) {
    if world.contains_resource::<crate::NothingDrawn>() {
        return;
    }
    let zones: Vec<(String, bool)> = world
        .resource::<ArtZoneRegistry>()
        .zones
        .iter()
        .map(|(zone, entry)| (zone.clone(), entry.placed))
        .collect();
    if zones.is_empty() {
        return;
    }
    let plan = plan_art_zones(
        &zones,
        world.resource::<WantedArtZones>(),
        world.resource::<RequiredArtZones>(),
        world.resource::<KeptArtZones>(),
    );
    for zone in &plan.free {
        free_zone(world, zone);
    }
    for zone in &plan.place {
        place_zone(world, zone);
    }
}

fn place_zone(world: &mut World, zone: &str) {
    let place = {
        let mut registry = world.resource_mut::<ArtZoneRegistry>();
        let entry = registry
            .zones
            .get_mut(zone)
            .expect("planned zones are registered");
        entry.placed = true;
        entry.place
    };
    info!("art zone `{zone}` placed");
    place_in_art_zone(world, zone, |world| place(world, zone));
}

fn free_zone(world: &mut World, zone: &str) {
    let freed = {
        let mut registry = world.resource_mut::<ArtZoneRegistry>();
        let entry = registry
            .zones
            .get_mut(zone)
            .expect("planned zones are registered");
        entry.placed = false;
        entry.freed
    };
    let art: Vec<Entity> = world
        .query::<(Entity, &ArtZone)>()
        .iter(world)
        .filter(|(_, art)| art.0 == zone)
        .map(|(entity, _)| entity)
        .collect();
    let count = art.len();
    for entity in art {
        forget_prefab(world, entity);
        world.entity_mut(entity).despawn();
    }
    info!("art zone `{zone}` freed ({count} roots)");
    freed(world, zone);
}

/// Inserts or removes [`ArtLoadingHold`], its loading screen and its pending work.
fn update_art_loading_hold(world: &mut World) {
    let needed = !world.contains_resource::<crate::NothingDrawn>() && {
        let required = world.resource::<RequiredArtZones>().clone();
        let registered: BTreeSet<String> = required
            .0
            .iter()
            .filter(|zone| world.resource::<ArtZoneRegistry>().is_registered(zone))
            .cloned()
            .collect();
        let statuses: BTreeMap<String, ArtZoneStatus> = registered
            .iter()
            .map(|zone| (zone.clone(), art_zone_status(world, zone)))
            .collect();
        hold_needed(
            &required,
            |zone| registered.contains(zone),
            |zone| statuses[zone],
        )
    };
    let holding = world.resource::<ArtHoldWork>().holding;
    if needed == holding {
        return;
    }
    world.resource_mut::<ArtHoldWork>().holding = needed;
    if needed {
        info!("art loading hold on: a required art zone is not drawn yet");
        world.insert_resource(ArtLoadingHold);
        world.resource_mut::<PendingCommandWork>().start();
        spawn_loading_screen(world);
    } else {
        info!("art loading hold off");
        world.remove_resource::<ArtLoadingHold>();
        world.resource_mut::<PendingCommandWork>().finish();
        let screens: Vec<Entity> = world
            .query::<(Entity, &Name)>()
            .iter(world)
            .filter(|(_, name)| name.as_str() == ART_LOADING_SCREEN_NAME)
            .map(|(entity, _)| entity)
            .collect();
        for entity in screens {
            world.entity_mut(entity).despawn();
        }
    }
}

fn spawn_loading_screen(world: &mut World) {
    let theme = world.resource::<retreat_engine_api::UiTheme>().clone();
    let font = crate::ui_theme::theme_font(
        &theme,
        world.resource::<crate::ui_theme::UiThemeAssets>(),
        crate::ui_theme::FontRole::Title,
        theme.loading.text_size,
    );
    world
        .spawn((
            Name::new(ART_LOADING_SCREEN_NAME),
            // Above panels, the HUD and item windows.
            GlobalZIndex(100),
            Node {
                width: percent(100),
                height: percent(100),
                justify_content: JustifyContent::Center,
                align_items: AlignItems::Center,
                ..default()
            },
            BackgroundColor(theme.loading.fill),
        ))
        .with_child((Text::new("Loading…"), font, TextColor(theme.loading.text)));
}

fn registered_zone(
    world: &World,
    args: &CommandArgs,
) -> Result<String, retreat_engine_api::CommandError> {
    let zone: String = args.parse(0, "zone")?;
    let registry = world.resource::<ArtZoneRegistry>();
    if !registry.is_registered(&zone) {
        return Err(args.failure(format!(
            "`{zone}` is not a registered art zone; the zones are {:?} (register_art_zone)",
            registry.zone_ids()
        )));
    }
    Ok(zone)
}

fn art_zone_keep_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let zone = registered_zone(world, args)?;
    world.resource_mut::<KeptArtZones>().0.insert(zone);
    Ok(CommandOutcome::Continue)
}

fn art_zone_release_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let zone = registered_zone(world, args)?;
    world.resource_mut::<KeptArtZones>().0.remove(&zone);
    Ok(CommandOutcome::Continue)
}

fn art_zone_status_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(0)?;
    for zone in world.resource::<ArtZoneRegistry>().zone_ids() {
        let status = art_zone_status(world, &zone);
        let wanted = world.resource::<WantedArtZones>().is_wanted(&zone);
        let required = world.resource::<RequiredArtZones>().0.contains(&zone);
        let kept = world.resource::<KeptArtZones>().0.contains(&zone);
        info!(
            "art-zone {zone} {} wanted={wanted} required={required} kept={kept}",
            status.word()
        );
    }
    Ok(CommandOutcome::Continue)
}

fn assert_art_zone_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let zone = registered_zone(world, args)?;
    let expected: String = args.parse(1, "status")?;
    if !["unplaced", "loading", "ready"].contains(&expected.as_str()) {
        return Err(args.failure(format!(
            "status must be unplaced, loading or ready, got `{expected}`"
        )));
    }
    let actual = art_zone_status(world, &zone).word();
    if actual != expected {
        return Err(args.failure(format!(
            "art zone `{zone}` is {actual}, expected {expected}"
        )));
    }
    Ok(CommandOutcome::Continue)
}

fn assert_art_loading_hold_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let expected: String = args.parse(0, "on|off")?;
    let expected = match expected.as_str() {
        "on" => true,
        "off" => false,
        _ => return Err(args.failure(format!("expected on or off, got `{expected}`"))),
    };
    let actual = world.contains_resource::<ArtLoadingHold>();
    if actual != expected {
        return Err(args.failure(format!(
            "the art loading hold is {}, expected {}",
            if actual { "on" } else { "off" },
            if expected { "on" } else { "off" }
        )));
    }
    Ok(CommandOutcome::Continue)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn zones(list: &[(&str, bool)]) -> Vec<(String, bool)> {
        list.iter().map(|(z, p)| (z.to_string(), *p)).collect()
    }

    fn set(list: &[&str]) -> BTreeSet<String> {
        list.iter().map(|z| z.to_string()).collect()
    }

    #[test]
    fn wanted_zones_are_placed_and_unwanted_placed_zones_freed() {
        let plan = plan_art_zones(
            &zones(&[("city", true), ("d1", false), ("d2", true), ("d3", false)]),
            &WantedArtZones::only(["d1"]),
            &RequiredArtZones::default(),
            &KeptArtZones::default(),
        );
        assert_eq!(plan.place, vec!["d1".to_string()]);
        assert_eq!(plan.free, vec!["city".to_string(), "d2".to_string()]);
    }

    #[test]
    fn all_places_everything_and_frees_nothing() {
        let plan = plan_art_zones(
            &zones(&[("city", true), ("d1", false)]),
            &WantedArtZones::All,
            &RequiredArtZones::default(),
            &KeptArtZones::default(),
        );
        assert_eq!(plan.place, vec!["d1".to_string()]);
        assert!(plan.free.is_empty());
    }

    #[test]
    fn required_and_kept_zones_count_as_wanted() {
        let plan = plan_art_zones(
            &zones(&[("city", true), ("d1", false), ("d2", true)]),
            &WantedArtZones::only(Vec::<String>::new()),
            &RequiredArtZones(set(&["d1"])),
            &KeptArtZones(set(&["d2"])),
        );
        assert_eq!(plan.place, vec!["d1".to_string()]);
        assert_eq!(plan.free, vec!["city".to_string()]);
    }

    #[test]
    fn the_hold_waits_only_for_registered_required_zones_that_are_not_ready() {
        let required = RequiredArtZones(set(&["city", "nothing_drawn_here"]));
        let registered = |zone: &str| zone == "city";
        assert!(hold_needed(&required, registered, |_| {
            ArtZoneStatus::Loading
        }));
        assert!(hold_needed(&required, registered, |_| {
            ArtZoneStatus::Unplaced
        }));
        assert!(!hold_needed(&required, registered, |_| {
            ArtZoneStatus::Ready
        }));
        assert!(!hold_needed(
            &RequiredArtZones::default(),
            registered,
            |_| ArtZoneStatus::Loading
        ));
    }
}
