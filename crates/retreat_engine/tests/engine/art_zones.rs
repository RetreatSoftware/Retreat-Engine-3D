//! Art zones (scaling plan S2, contract `retreat_engine_api/src/art_zones.rs`): a wanted zone is
//! placed and what its hook spawned is tagged; an unwanted placed zone is despawned with its children
//! and its freed hook runs; a required zone still loading holds input, the script and draws the
//! loading screen; nothing happens where nothing is drawn.

use bevy::prelude::*;
use retreat_engine::{
    ART_LOADING_SCREEN_NAME, AppArtZoneExt, ArtLoadingHold, ArtZoneStatus, ArtZonesPlugin,
    CommandScript, KeptArtZones, NothingDrawn, PendingCommandWork, PerfCommandsPlugin, Prefab,
    PrefabCommandsPlugin, RetreatCommandsPlugin, art_zone_status, dispatch_command_line,
    place_in_art_zone,
};
use retreat_engine_api::{ArtZone, RequiredArtZones, WantedArtZones, run_command_line};

/// The zones whose freed hook ran, in order.
#[derive(Resource, Default)]
struct FreedCalls(Vec<String>);

/// Spawns `<zone>/rock` with a child and `<zone>/lamp`.
fn place_rocks(world: &mut World, zone: &str) {
    world
        .spawn((Name::new(format!("{zone}/rock")), Transform::default()))
        .with_child((Name::new(format!("{zone}/rock_part")), Transform::default()));
    world.spawn(Name::new(format!("{zone}/lamp")));
}

fn note_freed(world: &mut World, zone: &str) {
    world.resource_mut::<FreedCalls>().0.push(zone.to_string());
}

/// Places one background prefab (one part: an empty glTF node, so it loads without a GPU).
fn place_prefab(world: &mut World, zone: &str) {
    dispatch_command_line(
        world,
        "test",
        &format!("prefab.spawn_in_background {zone}/house prefabs/one_part.prefab.json 0 0 0 0"),
    );
}

fn test_app(script: Option<&str>) -> App {
    let mut app = App::new();
    app.add_plugins((
        MinimalPlugins,
        AssetPlugin {
            file_path: "tests/assets".to_string(),
            ..default()
        },
    ))
    .add_plugins((
        bevy::world_serialization::WorldSerializationPlugin,
        bevy::gltf::GltfPlugin::default(),
    ))
    .add_plugins(RetreatCommandsPlugin {
        seed: 0,
        command_script: script.map(|text| CommandScript::from_text("art.cmds", text)),
    })
    .add_plugins((PrefabCommandsPlugin, ArtZonesPlugin, PerfCommandsPlugin))
    .init_resource::<FreedCalls>()
    .register_art_zone("city", place_rocks, note_freed)
    .register_art_zone("cave", place_rocks, note_freed)
    .register_art_zone("vault", place_prefab, note_freed);
    // The glTF loader is registered in `GltfPlugin::finish`.
    app.finish();
    app.cleanup();
    app
}

fn names(app: &mut App) -> Vec<String> {
    let mut names: Vec<String> = app
        .world_mut()
        .query::<&Name>()
        .iter(app.world())
        .map(|name| name.to_string())
        .collect();
    names.sort();
    names
}

fn want(app: &mut App, zones: &[&str]) {
    *app.world_mut().resource_mut::<WantedArtZones>() = WantedArtZones::only(zones.iter().copied());
}

#[test]
fn wanted_zones_are_placed_and_tagged_and_unwanted_ones_freed_with_their_children() {
    let mut app = test_app(None);
    want(&mut app, &["city"]);
    app.update();
    assert_eq!(
        names(&mut app),
        ["city/lamp", "city/rock", "city/rock_part"]
    );
    let tagged: Vec<String> = app
        .world_mut()
        .query::<(&Name, &ArtZone)>()
        .iter(app.world())
        .map(|(name, zone)| format!("{name}={}", zone.0))
        .collect();
    assert_eq!(tagged.len(), 2, "roots only: {tagged:?}");
    assert!(tagged.iter().all(|entry| entry.ends_with("=city")));
    assert_eq!(
        art_zone_status(app.world_mut(), "city"),
        ArtZoneStatus::Ready
    );
    assert_eq!(
        art_zone_status(app.world_mut(), "cave"),
        ArtZoneStatus::Unplaced
    );

    want(&mut app, &["cave"]);
    app.update();
    assert_eq!(
        names(&mut app),
        ["cave/lamp", "cave/rock", "cave/rock_part"]
    );
    assert_eq!(app.world().resource::<FreedCalls>().0, ["city"]);
    assert_eq!(
        art_zone_status(app.world_mut(), "city"),
        ArtZoneStatus::Unplaced
    );

    // Placing again after a free spawns the art again.
    want(&mut app, &["cave", "city"]);
    app.update();
    assert_eq!(names(&mut app).len(), 6);
}

#[test]
fn the_default_places_every_zone_and_a_kept_zone_stays_while_unwanted() {
    let mut app = test_app(None);
    app.update();
    assert_eq!(
        art_zone_status(app.world_mut(), "cave"),
        ArtZoneStatus::Ready
    );
    assert_eq!(
        art_zone_status(app.world_mut(), "city"),
        ArtZoneStatus::Ready
    );

    run_command_line(app.world_mut(), "art_zone.keep cave").unwrap();
    assert!(app.world().resource::<KeptArtZones>().0.contains("cave"));
    want(&mut app, &[]);
    app.update();
    assert_eq!(
        art_zone_status(app.world_mut(), "cave"),
        ArtZoneStatus::Ready
    );
    assert_eq!(
        art_zone_status(app.world_mut(), "city"),
        ArtZoneStatus::Unplaced
    );
    run_command_line(app.world_mut(), "art_zone.release cave").unwrap();
    app.update();
    assert_eq!(
        art_zone_status(app.world_mut(), "cave"),
        ArtZoneStatus::Unplaced
    );

    let error = run_command_line(app.world_mut(), "art_zone.keep nowhere").unwrap_err();
    assert!(
        error
            .to_string()
            .contains("`nowhere` is not a registered art zone"),
        "{error}"
    );
}

#[test]
fn art_placed_later_joins_its_zone_and_goes_with_it() {
    let mut app = test_app(None);
    want(&mut app, &["city"]);
    app.update();
    place_in_art_zone(app.world_mut(), "city", |world| {
        world.spawn(Name::new("city/portal_arch"));
    });
    want(&mut app, &[]);
    app.update();
    assert!(names(&mut app).is_empty(), "{:?}", names(&mut app));
}

/// Updates a freed zone's assets may take to leave `Assets` (see the use).
const ASSET_FREE_UPDATES: usize = 8;

#[test]
fn a_required_zone_still_loading_holds_input_and_the_script_and_shows_the_loading_screen() {
    let mut app = test_app(Some("wait 100000\n"));
    want(&mut app, &[]);
    app.world_mut().resource_mut::<RequiredArtZones>().0 = ["vault".to_string()].into();
    app.update();
    assert_eq!(
        art_zone_status(app.world_mut(), "vault"),
        ArtZoneStatus::Loading
    );
    assert!(app.world().contains_resource::<ArtLoadingHold>());
    assert!(app.world().resource::<PendingCommandWork>().is_busy());
    assert!(
        names(&mut app)
            .iter()
            .any(|name| name == ART_LOADING_SCREEN_NAME)
    );
    run_command_line(app.world_mut(), "assert.art_loading_hold on").unwrap();

    let mut updates = 0;
    while app.world().contains_resource::<ArtLoadingHold>() {
        std::thread::sleep(std::time::Duration::from_millis(5));
        app.update();
        updates += 1;
        assert!(updates < 2000, "the prefab never loaded");
    }
    assert_eq!(
        art_zone_status(app.world_mut(), "vault"),
        ArtZoneStatus::Ready
    );
    assert!(!app.world().resource::<PendingCommandWork>().is_busy());
    assert!(
        !names(&mut app)
            .iter()
            .any(|name| name == ART_LOADING_SCREEN_NAME)
    );
    run_command_line(app.world_mut(), "assert.art_zone vault ready").unwrap();
    assert_eq!(app.world().resource::<Assets<Prefab>>().len(), 1);
    run_command_line(app.world_mut(), "perf.assets").unwrap();

    // No longer required nor wanted: freed, and the prefab asset goes with it.
    // Assets free in chains (the prefab holds its scenes' handles), and Bevy does not order the
    // per-type asset tracking systems, so the scene asset is freed one or two updates after the
    // prefab (the test failed about 1 run in 10 with exactly two updates). Allow a few.
    app.world_mut().resource_mut::<RequiredArtZones>().0.clear();
    for _ in 0..ASSET_FREE_UPDATES {
        app.update();
        let prefabs = app.world().resource::<Assets<Prefab>>().len();
        let scenes = app.world().resource::<Assets<WorldAsset>>().len();
        if prefabs == 0 && scenes == 0 {
            break;
        }
    }
    assert_eq!(
        app.world().resource::<Assets<Prefab>>().len(),
        0,
        "the freed zone's prefab asset"
    );
    assert_eq!(
        app.world().resource::<Assets<WorldAsset>>().len(),
        0,
        "the freed zone's scene asset"
    );
    assert_eq!(
        art_zone_status(app.world_mut(), "vault"),
        ArtZoneStatus::Unplaced
    );
}

#[test]
fn nothing_is_placed_or_held_where_nothing_is_drawn() {
    let mut app = test_app(None);
    app.init_resource::<NothingDrawn>();
    app.world_mut().resource_mut::<RequiredArtZones>().0 = ["city".to_string()].into();
    app.update();
    assert!(names(&mut app).is_empty());
    assert!(!app.world().contains_resource::<ArtLoadingHold>());
    run_command_line(app.world_mut(), "assert.art_zone city unplaced").unwrap();
}
