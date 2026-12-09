//! `prefab.*` without a window or GPU: a missing file keeps the placeholder (`prefab.replace`) or
//! fails (`prefab.spawn`), a broken file fails, an app that never draws loads nothing. Placing a
//! real prefab is checked by `scripts/verify/prefab.cmds` (it needs rendering for the snapshot).

use bevy::prelude::*;
use retreat_engine::{
    CommandScript, NothingDrawn, PrefabCommandsPlugin, RetreatCommandsPlugin,
    register_licensed_asset_source,
};

const MAX_UPDATES: u32 = 200;

fn run_script(text: &str, drawn: bool) -> (AppExit, Option<String>, App) {
    let mut app = App::new();
    register_licensed_asset_source(&mut app);
    app.add_plugins((
        MinimalPlugins,
        AssetPlugin {
            file_path: "tests/assets".to_string(),
            ..default()
        },
    ))
    .init_asset::<WorldAsset>()
    .add_plugins(RetreatCommandsPlugin {
        seed: 0,
        command_script: Some(CommandScript::from_text("test.cmds", text)),
    })
    .add_plugins(PrefabCommandsPlugin);
    if !drawn {
        app.init_resource::<NothingDrawn>();
    }
    app.world_mut()
        .spawn((Name::new("placeholder"), Visibility::default()));
    for _ in 0..MAX_UPDATES {
        app.update();
        if let Some(exit) = app.should_exit() {
            let failure = app
                .world()
                .resource::<CommandScript>()
                .failure()
                .map(String::from);
            return (exit, failure, app);
        }
    }
    panic!("the script did not finish within {MAX_UPDATES} updates");
}

fn placeholder_visibility(app: &mut App) -> Visibility {
    let mut query = app.world_mut().query::<(&Name, &Visibility)>();
    *query
        .iter(app.world())
        .find(|(name, _)| name.as_str() == "placeholder")
        .unwrap()
        .1
}

#[test]
fn a_missing_replacement_keeps_the_placeholder_and_the_script_goes_on() {
    let (exit, failure, mut app) = run_script(
        "prefab.replace placeholder house licensed://nowhere/house.prefab.json 1 0 2 90\nassert.prefab house missing\nquit\n",
        true,
    );
    assert_eq!(exit, AppExit::Success, "{failure:?}");
    assert_eq!(placeholder_visibility(&mut app), Visibility::Inherited);
}

#[test]
fn a_missing_prefab_without_placeholder_fails_the_line() {
    let (exit, failure, _) = run_script(
        "prefab.spawn house prefabs/missing.prefab.json 0 0 0 0\nquit\n",
        true,
    );
    assert_eq!(exit, AppExit::error());
    let failure = failure.unwrap();
    assert!(
        failure.starts_with(
            "test.cmds:1: prefab `house` could not load `prefabs/missing.prefab.json`"
        ),
        "{failure}"
    );
}

#[test]
fn a_broken_prefab_file_fails_even_with_a_placeholder() {
    let (exit, failure, _) = run_script(
        "prefab.replace placeholder house prefabs/empty.prefab.json 0 0 0 0\nquit\n",
        true,
    );
    assert_eq!(exit, AppExit::error());
    let failure = failure.unwrap();
    assert!(failure.contains("the prefab has no parts"), "{failure}");
}

#[test]
fn an_app_that_never_draws_loads_nothing() {
    let (exit, failure, mut app) = run_script(
        "prefab.replace placeholder house prefabs/empty.prefab.json 0 0 0 0\nassert.prefab house not_drawn\nquit\n",
        false,
    );
    assert_eq!(exit, AppExit::Success, "{failure:?}");
    assert_eq!(placeholder_visibility(&mut app), Visibility::Inherited);
}

#[test]
fn bad_arguments_say_what_is_wrong() {
    let (_, failure, _) = run_script("prefab.spawn house prefabs/a.json 0 0 0 0\n", true);
    assert!(
        failure
            .unwrap()
            .contains("the file name must end in .prefab.json")
    );
    let (_, failure, _) = run_script(
        "prefab.replace nobody house prefabs/a.prefab.json 0 0 0 0\n",
        true,
    );
    assert!(failure.unwrap().contains("no entity is named `nobody`"));
    let (_, failure, _) = run_script("assert.prefab placeholder shown\n", true);
    assert!(failure.unwrap().contains("`placeholder` is not a prefab"));
}

#[test]
fn a_background_prefab_does_not_hold_the_next_line() {
    // Line 2 runs on the next tick, before the load can have ended (`advance_prefab_loads` runs
    // in `Update`, after the tick): with `prefab.replace` it would wait and see `missing`.
    let (exit, failure, _) = run_script(
        "prefab.replace_in_background placeholder house licensed://nowhere/house.prefab.json 1 0 2 90\nassert.prefab house missing\nquit\n",
        true,
    );
    assert_eq!(exit, AppExit::error());
    let failure = failure.unwrap();
    assert!(
        failure.contains("is loading, expected missing"),
        "{failure}"
    );
}

#[test]
fn wait_loaded_holds_the_script_until_background_prefabs_are_done() {
    let (exit, failure, mut app) = run_script(
        "prefab.replace_in_background placeholder house licensed://nowhere/house.prefab.json 1 0 2 90\nprefab.wait_loaded\nassert.prefab house missing\nprefab.wait_loaded\nquit\n",
        true,
    );
    assert_eq!(exit, AppExit::Success, "{failure:?}");
    assert_eq!(placeholder_visibility(&mut app), Visibility::Inherited);
}

#[test]
fn a_broken_background_prefab_still_fails_the_script() {
    // `prefab.wait_loaded`, not a fixed `wait`: on a loaded PC the asset load outlasted `wait 100`
    // (100 fast updates) and the script quit before the failure (2026-12-08, the full check).
    let (exit, failure, _) = run_script(
        "prefab.spawn_in_background house prefabs/empty.prefab.json 0 0 0 0\nprefab.wait_loaded\nquit\n",
        true,
    );
    assert_eq!(exit, AppExit::error());
    let failure = failure.unwrap();
    assert!(failure.contains("the prefab has no parts"), "{failure}");
}
