//! `prefab.*` without a window or GPU: a missing file keeps the placeholder (`prefab.replace`) or
//! fails (`prefab.spawn`), a broken file fails, an app that never draws loads nothing. Placing a
//! real prefab is checked by `scripts/verify/prefab.cmds` (it needs rendering for the snapshot).

use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use bevy::asset::io::memory::{Dir, MemoryAssetReader};
use bevy::asset::io::{
    AssetReader, AssetReaderError, AssetSourceBuilder, AssetSourceId, PathStream, Reader,
};
use bevy::asset::{AssetLoader, LoadContext};
use bevy::gltf::{GltfAssetLabel, GltfLoaderSettings};
use bevy::prelude::*;
use retreat_engine::{
    CommandScript, NothingDrawn, PendingCommandWork, PrefabCommandsPlugin, RetreatCommandsPlugin,
    register_licensed_asset_source,
};

/// Longest a test script may take. A wall-clock limit, not a count of updates: the asset loads run
/// on IO threads while `app.update()` returns at once, so 200 updates (the old limit) took 20 ms and
/// on a busy PC (a parallel cargo build) a file load outlasted them: five of these tests failed or
/// passed by chance (found 2026-12-10).
const MAX_WALL_TIME: Duration = Duration::from_secs(20);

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
    let started = std::time::Instant::now();
    while started.elapsed() < MAX_WALL_TIME {
        app.update();
        if let Some(exit) = app.should_exit() {
            let failure = app
                .world()
                .resource::<CommandScript>()
                .failure()
                .map(String::from);
            return (exit, failure, app);
        }
        std::thread::sleep(Duration::from_millis(1));
    }
    panic!("the script did not finish within {MAX_WALL_TIME:?}");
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

/// A two-part prefab of two model files that share one texture, like a kit whose models all point
/// at its palette.
const KIT_PREFAB: &str = r#"{"bounds_min": [0, 0, 0], "bounds_max": [1, 1, 1], "parts": [
    {"model": "../models/a.glb", "translation": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
    {"model": "../models/b.glb", "translation": [2, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}]}"#;

/// The shared texture every fake model file names.
const SHARED_TEXTURE: &str = "textures/palette.fake";

/// Stands in for a glTF file: its text is the path of its texture, loaded as a dependency only
/// once the file is read (as Bevy's glTF loader does with an external image), and it holds the
/// `Scene0` a prefab part instances. It takes the glTF settings because the prefab loader passes
/// them.
#[derive(Asset, TypePath)]
struct FakeModel;

#[derive(Default, TypePath)]
struct FakeModelLoader;

impl AssetLoader for FakeModelLoader {
    type Asset = FakeModel;
    type Settings = GltfLoaderSettings;
    type Error = std::io::Error;

    async fn load(
        &self,
        reader: &mut dyn Reader,
        _settings: &GltfLoaderSettings,
        load_context: &mut LoadContext<'_>,
    ) -> Result<FakeModel, Self::Error> {
        let mut bytes = Vec::new();
        reader.read_to_end(&mut bytes).await?;
        let texture_path = String::from_utf8(bytes).map_err(std::io::Error::other)?;
        // The scene depends on the texture, as a glTF scene does through its materials: the part
        // is in the world only once the texture is loaded too.
        load_context.labeled_asset_scope(GltfAssetLabel::Scene(0).to_string(), |scene| {
            let _texture: Handle<FakeTexture> = scene.load(texture_path.trim().to_string());
            Ok::<_, std::io::Error>(WorldAsset::new(World::new()))
        })?;
        Ok(FakeModel)
    }

    fn extensions(&self) -> &[&str] {
        &["glb"]
    }
}

#[derive(Asset, TypePath)]
struct FakeTexture;

#[derive(Default, TypePath)]
struct FakeTextureLoader;

impl AssetLoader for FakeTextureLoader {
    type Asset = FakeTexture;
    type Settings = ();
    type Error = std::io::Error;

    async fn load(
        &self,
        reader: &mut dyn Reader,
        _settings: &(),
        _load_context: &mut LoadContext<'_>,
    ) -> Result<FakeTexture, Self::Error> {
        let mut bytes = Vec::new();
        reader.read_to_end(&mut bytes).await?;
        Ok(FakeTexture)
    }

    fn extensions(&self) -> &[&str] {
        &["fake"]
    }
}

/// Files in memory whose reads each wait until the test releases that file (a slow download).
/// Bevy's own `GatedReader` is compiled only for Bevy's tests.
#[derive(Clone)]
struct HeldFilesReader {
    files: MemoryAssetReader,
    released: Arc<Mutex<HashSet<PathBuf>>>,
}

impl HeldFilesReader {
    fn release(&self, path: &str) {
        self.released.lock().unwrap().insert(PathBuf::from(path));
    }
}

impl AssetReader for HeldFilesReader {
    async fn read<'a>(&'a self, path: &'a Path) -> Result<impl Reader + 'a, AssetReaderError> {
        while !self.released.lock().unwrap().contains(path) {
            bevy::tasks::futures_lite::future::yield_now().await;
            std::thread::sleep(Duration::from_millis(1));
        }
        self.files.read(path).await
    }

    async fn read_meta<'a>(&'a self, path: &'a Path) -> Result<impl Reader + 'a, AssetReaderError> {
        self.files.read_meta(path).await
    }

    async fn read_directory<'a>(
        &'a self,
        path: &'a Path,
    ) -> Result<Box<PathStream>, AssetReaderError> {
        self.files.read_directory(path).await
    }

    async fn is_directory<'a>(&'a self, path: &'a Path) -> Result<bool, AssetReaderError> {
        self.files.is_directory(path).await
    }
}

/// An app whose asset reads each wait until the test releases that file.
fn held_kit_app(script: &str) -> (App, HeldFilesReader) {
    let files = Dir::new(PathBuf::new());
    files.insert_asset_text(Path::new("prefabs/kit.prefab.json"), KIT_PREFAB);
    files.insert_asset_text(Path::new("models/a.glb"), SHARED_TEXTURE);
    files.insert_asset_text(Path::new("models/b.glb"), SHARED_TEXTURE);
    files.insert_asset_text(Path::new(SHARED_TEXTURE), "palette");
    let reader = HeldFilesReader {
        files: MemoryAssetReader { root: files },
        released: Arc::default(),
    };
    let source_reader = reader.clone();
    let mut app = App::new();
    app.register_asset_source(
        AssetSourceId::Default,
        AssetSourceBuilder::new(move || Box::new(source_reader.clone())),
    );
    register_licensed_asset_source(&mut app);
    app.add_plugins((MinimalPlugins, AssetPlugin::default()))
        .init_asset::<WorldAsset>()
        .init_asset::<FakeModel>()
        .init_asset::<FakeTexture>()
        .register_asset_loader(FakeModelLoader)
        .register_asset_loader(FakeTextureLoader)
        .add_plugins(RetreatCommandsPlugin {
            seed: 0,
            command_script: Some(CommandScript::from_text("test.cmds", script)),
        })
        .add_plugins(PrefabCommandsPlugin);
    (app, reader)
}

fn pending_progress(app: &App) -> u64 {
    app.world().resource::<PendingCommandWork>().progress()
}

/// Runs updates until `progress` has moved past `before`; asset reads run on other threads, so
/// this waits for them a little each update. Panics naming `what` when it never does.
fn update_until_progress_passes(app: &mut App, before: u64, what: &str) {
    for _ in 0..2000 {
        app.update();
        if pending_progress(app) > before {
            return;
        }
        std::thread::sleep(Duration::from_millis(1));
    }
    panic!("no progress was counted after {what} (progress stayed {before})");
}

#[test]
fn each_part_file_that_arrives_is_progress_while_a_shared_texture_is_still_held() {
    // Fixed 2026-12-09: in the browser a kit's shared palette is requested only once a model file
    // is read, so its download queues behind every model's, and no prefab of the kit is shown before
    // the last download. Counting only shown prefabs as progress failed `prefab.wait_loaded` after
    // 30 s while the model files were still arriving.
    let (mut app, files) = held_kit_app(
        "prefab.spawn_in_background kit prefabs/kit.prefab.json 0 0 0 0
prefab.wait_loaded
quit
",
    );
    files.release("prefabs/kit.prefab.json");
    for _ in 0..50 {
        app.update();
        std::thread::sleep(Duration::from_millis(1));
    }
    let waiting = pending_progress(&app);
    assert!(
        app.world().resource::<PendingCommandWork>().is_busy(),
        "`prefab.wait_loaded` must hold the script while the kit loads"
    );
    for _ in 0..50 {
        app.update();
    }
    assert_eq!(
        pending_progress(&app),
        waiting,
        "frames alone are not progress: nothing arrived"
    );

    files.release("models/a.glb");
    update_until_progress_passes(&mut app, waiting, "the first model file arrived");
    let after_first = pending_progress(&app);
    files.release("models/b.glb");
    update_until_progress_passes(&mut app, after_first, "the second model file arrived");
    assert!(
        app.world().resource::<PendingCommandWork>().is_busy(),
        "the kit is not loaded while its shared texture is held"
    );
    assert!(
        app.should_exit().is_none(),
        "the script must still be waiting"
    );
}
