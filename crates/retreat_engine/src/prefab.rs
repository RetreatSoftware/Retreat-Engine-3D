//! Prefabs: a building or prop made of many glTF parts, read from a `.prefab.json` file.
//!
//! A game's art pipeline writes the file (Dungeon-Crawler: `scripts/medieval_town/convert.py`):
//! `{"bounds_min": [x, y, z], "bounds_max": [x, y, z], "parts": [{"model": "../meshes/a.gltf",
//! "translation": [x, y, z], "rotation": [x, y, z, w], "scale": [x, y, z]}]}` in metres, Y up.
//! A part's `model` is relative to the prefab file. Each distinct model file loads once and every
//! part is an instance of its first scene, so parts share meshes, materials and textures.
//!
//! Commands:
//! - `prefab.spawn <name> <path> <x> <y> <z> <yaw_degrees>`: places the prefab; the script waits
//!   until every part is in the world and fails when the file or a part cannot load.
//! - `prefab.replace <placeholder> <name> <path> <x> <y> <z> <yaw_degrees>`: the same, then hides
//!   the entity `<placeholder>` (its collision stays). When the prefab file does not exist the
//!   placeholder stays shown and the script goes on: art that is only on some machines (the
//!   licensed `assets_licensed/` folder) never breaks a check. A file that exists but is broken
//!   still fails.
//! - `prefab.spawn_in_background ...` and `prefab.replace_in_background ...` (same arguments):
//!   the same, but the script does not wait: the next line runs at once while the art loads. For
//!   art a game places at startup (Dungeon-Crawler's city): before, the startup loads held a
//!   script's first line, and a city's worth of art in a software-rendered browser took longer
//!   than `PENDING_WORK_TIMEOUT` (a network client then failed before it ever logged in). A
//!   broken file or part still fails the running script.
//! - `prefab.wait_loaded`: holds the script (no tick runs) until no prefab is loading. Its
//!   timeout restarts each time one of them is shown or one of their part files arrives, so it
//!   fails only when loading stalls. A script whose pictures should show the art waits with it
//!   first.
//! - `assert.prefab <name> <shown|missing|not_drawn>`.
//!
//! Progress is counted per part file, not only per shown prefab (fixed 2026-12-09, the crawler's
//! browser checks failing on `mines_art.place` + `prefab.wait_loaded`). Every model of an art kit
//! points at the kit's one palette texture, and a model's textures are requested only once the
//! model file is read. So the palette's request waits behind every model's (113 for the mines),
//! no prefab of the kit is shown before the last model has downloaded and loaded, and then all in
//! the same frame. While downloads are slow (a busy PC; the mines took 78.5 s) the page keeps
//! drawing frames, so counting only shown prefabs saw no progress for the whole download and failed
//! after 30 s while the model files were still arriving (reproduced with a slowed file server).
//!
//! Prefabs are only looks: an app that never draws (`NothingDrawn`: servers, bots) loads nothing
//! and records `not_drawn`. Textures are kept on the GPU only (`RenderAssetUsages::RENDER_WORLD`),
//! so a building's textures do not also stay in main memory.

use bevy::asset::io::{AssetReaderError, AssetSource, AssetSourceBuilder};
use bevy::asset::{
    AssetLoadError, AssetLoader, AssetPath, LoadContext, RenderAssetUsages, io::Reader,
};
use bevy::asset::{LoadState, RecursiveDependencyLoadState};
use bevy::gltf::{GltfAssetLabel, GltfLoaderSettings};
use bevy::image::{ImageAddressMode, ImageSamplerDescriptor};
use bevy::platform::collections::HashSet;
use bevy::platform::time::Instant;
use bevy::prelude::*;
use bevy::world_serialization::WorldInstanceReady;
use retreat_engine_api::serde_json;
use retreat_engine_api::{AppCommandExt, CommandArgs, CommandOutcome, CommandResult};
use serde::Deserialize;

use crate::PendingCommandWork;
use crate::asset_paths::resolve_asset_location;
use crate::command_script::fail_running_script;
use crate::entity_names::{ensure_name_is_free, find_unique_entity_by_name};
use crate::platform::HAS_FILE_SYSTEM;

/// The asset source of art that is only on some machines: `licensed://<path>` reads
/// `<LICENSED_ASSET_FOLDER>/<path>` beside the app's `assets` folder natively (same base folder) and
/// over HTTP in the browser (a web build copies it there, `build_web.mjs --licensed`). Nothing is
/// ever written there. A game keeps the folder out of git (licensed files).
pub const LICENSED_ASSET_SOURCE: &str = "licensed";
/// The folder `licensed://` reads.
pub const LICENSED_ASSET_FOLDER: &str = "assets_licensed";

/// Adds the `licensed://` asset source (read only). Must run before `AssetPlugin` is added;
/// `RetreatEnginePlugin` calls it first thing, tests call it before `AssetPlugin`.
pub fn register_licensed_asset_source(app: &mut App) {
    app.register_asset_source(
        LICENSED_ASSET_SOURCE,
        AssetSourceBuilder::new(AssetSource::get_default_reader(
            LICENSED_ASSET_FOLDER.to_string(),
        )),
    );
}

/// The file ending prefab files must have.
pub const PREFAB_FILE_SUFFIX: &str = ".prefab.json";

/// Registers the prefab asset, its loader and the `prefab.*` commands.
pub struct PrefabCommandsPlugin;

impl Plugin for PrefabCommandsPlugin {
    fn build(&self, app: &mut App) {
        app.init_asset::<Prefab>()
            .register_asset_loader(PrefabLoader)
            .register_command(
                "prefab.spawn",
                "prefab.spawn <name> <path> <x> <y> <z> <yaw_degrees>",
                prefab_spawn_command,
            )
            .register_command(
                "prefab.replace",
                "prefab.replace <placeholder> <name> <path> <x> <y> <z> <yaw_degrees>",
                prefab_replace_command,
            )
            .register_command(
                "prefab.spawn_in_background",
                "prefab.spawn_in_background <name> <path> <x> <y> <z> <yaw_degrees>",
                prefab_spawn_in_background_command,
            )
            .register_command(
                "prefab.replace_in_background",
                "prefab.replace_in_background <placeholder> <name> <path> <x> <y> <z> <yaw_degrees>",
                prefab_replace_in_background_command,
            )
            .register_command(
                "prefab.wait_loaded",
                "prefab.wait_loaded",
                prefab_wait_loaded_command,
            )
            .init_resource::<PrefabLoadWaits>()
            .register_command(
                "assert.prefab",
                "assert.prefab <name> <shown|missing|not_drawn>",
                assert_prefab_command,
            )
            .add_systems(
                Update,
                (advance_prefab_loads, finish_prefab_load_waits).chain(),
            )
            .add_observer(count_ready_part);
    }
}

/// One part as written in the file.
#[derive(Debug, Clone, PartialEq, Deserialize)]
pub struct PrefabPartFile {
    pub model: String,
    pub translation: [f32; 3],
    pub rotation: [f32; 4],
    pub scale: [f32; 3],
}

/// A whole prefab file.
#[derive(Debug, Clone, PartialEq, Deserialize)]
pub struct PrefabFile {
    pub bounds_min: [f32; 3],
    pub bounds_max: [f32; 3],
    pub parts: Vec<PrefabPartFile>,
}

/// Reads and checks a prefab file. Pure, so it is tested directly. Errors name the part and say
/// what is wrong.
pub fn parse_prefab_file(bytes: &[u8]) -> Result<PrefabFile, String> {
    let file: PrefabFile = serde_json::from_slice(bytes).map_err(|error| {
        format!("not a prefab file ({error}); expected {{\"bounds_min\", \"bounds_max\", \"parts\": [{{\"model\", \"translation\", \"rotation\", \"scale\"}}]}}")
    })?;
    if file.parts.is_empty() {
        return Err("the prefab has no parts".to_string());
    }
    for (index, part) in file.parts.iter().enumerate() {
        let numbers = part
            .translation
            .iter()
            .chain(&part.rotation)
            .chain(&part.scale);
        if !numbers.clone().all(|value| value.is_finite()) {
            return Err(format!(
                "part {index} (`{}`) has a number that is not finite",
                part.model
            ));
        }
        let length = Vec4::from_array(part.rotation).length();
        if (length - 1.0).abs() > 1.0e-3 {
            return Err(format!(
                "part {index} (`{}`) has a rotation of length {length}; it must be a unit quaternion [x, y, z, w]",
                part.model
            ));
        }
        if part.scale.iter().any(|value| *value <= 0.0) {
            return Err(format!(
                "part {index} (`{}`) has scale {:?}; every axis must be positive",
                part.model, part.scale
            ));
        }
        let model = part.model.to_ascii_lowercase();
        if !(model.ends_with(".gltf") || model.ends_with(".glb")) {
            return Err(format!(
                "part {index} model `{}` is not a .gltf or .glb file",
                part.model
            ));
        }
    }
    Ok(file)
}

impl PrefabPartFile {
    pub fn transform(&self) -> Transform {
        Transform {
            translation: Vec3::from_array(self.translation),
            rotation: Quat::from_array(self.rotation).normalize(),
            scale: Vec3::from_array(self.scale),
        }
    }
}

/// A loaded prefab: each part's scene (shared between parts of the same model) and transform.
#[derive(Asset, TypePath, Debug)]
pub struct Prefab {
    pub parts: Vec<(Handle<WorldAsset>, Transform)>,
}

#[derive(Default, TypePath)]
struct PrefabLoader;

impl AssetLoader for PrefabLoader {
    type Asset = Prefab;
    type Settings = ();
    type Error = std::io::Error;

    async fn load(
        &self,
        reader: &mut dyn Reader,
        _settings: &(),
        load_context: &mut LoadContext<'_>,
    ) -> Result<Prefab, Self::Error> {
        let mut bytes = Vec::new();
        reader.read_to_end(&mut bytes).await?;
        let file = parse_prefab_file(&bytes).map_err(std::io::Error::other)?;
        let base = load_context.path().clone();
        let parts = file
            .parts
            .iter()
            .map(|part| {
                let model = base.resolve_embed(&AssetPath::parse(&part.model));
                let scene: Handle<WorldAsset> = load_context
                    .load_builder()
                    .with_settings(|settings: &mut GltfLoaderSettings| {
                        // Textures and materials live on the GPU only; prefabs need no cameras,
                        // lights or animations from the file.
                        settings.load_materials = RenderAssetUsages::RENDER_WORLD;
                        // Trilinear and anisotropic filtering for every texture of a prefab (with
                        // `.mip.png` mipmaps, distant walls stay sharp instead of shimmering).
                        settings.default_sampler = Some(prefab_texture_sampler());
                        settings.override_sampler = true;
                        settings.load_cameras = false;
                        settings.load_lights = false;
                        settings.load_animations = false;
                    })
                    .load(GltfAssetLabel::Scene(0).from_asset(model));
                (scene, part.transform())
            })
            .collect();
        Ok(Prefab { parts })
    }

    fn extensions(&self) -> &[&str] {
        &["prefab.json"]
    }
}

/// The sampler of prefab textures: linear between pixels and mip levels, repeating, anisotropic.
fn prefab_texture_sampler() -> ImageSamplerDescriptor {
    let mut sampler = ImageSamplerDescriptor {
        anisotropy_clamp: PREFAB_TEXTURE_ANISOTROPY,
        ..ImageSamplerDescriptor::linear()
    };
    sampler.set_address_mode(ImageAddressMode::Repeat);
    sampler
}

/// Anisotropic filtering of prefab textures (sharper walls seen at a slant). 16 is the most wgpu
/// accepts; a GPU without it filters normally.
const PREFAB_TEXTURE_ANISOTROPY: u16 = 16;

/// Where a placed prefab is; `assert.prefab` reads it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PrefabState {
    /// The file or its parts are loading, or the parts are being spawned.
    Loading,
    /// Every part is in the world (and the placeholder, if any, is hidden).
    Shown,
    /// `prefab.replace` found no file: the placeholder stays.
    Missing,
    /// The app never draws, so nothing was loaded.
    NotDrawn,
}

impl PrefabState {
    fn word(self) -> &'static str {
        match self {
            PrefabState::Loading => "loading",
            PrefabState::Shown => "shown",
            PrefabState::Missing => "missing",
            PrefabState::NotDrawn => "not_drawn",
        }
    }
}

/// A placed prefab (the entity named by the command).
#[derive(Component, Debug)]
pub struct PrefabInstance {
    pub state: PrefabState,
    handle: Option<Handle<Prefab>>,
    path: String,
    placeholder: Option<Entity>,
    /// Parts spawned whose scene is not in the world yet.
    parts_waiting: usize,
    parts_spawned: bool,
    /// How many distinct part files (models) of this prefab had arrived when last counted
    /// ([`count_arrived_part_files`]); each new one is progress for a waiting script.
    part_files_arrived: usize,
    started: Instant,
    /// Whether this load is `PendingCommandWork` (the script waits for it: `prefab.spawn`,
    /// `prefab.replace`) or loads in the background (`*_in_background`).
    holds_script: bool,
}

/// Whether a command's script waits for the prefab it places.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum PrefabWait {
    HoldScript,
    Background,
}

/// How many `prefab.wait_loaded` lines are waiting (each started one piece of
/// `PendingCommandWork`, finished when no prefab is loading any more).
#[derive(Resource, Debug, Default)]
struct PrefabLoadWaits {
    waiting: u32,
}

/// A part entity: which prefab it belongs to.
#[derive(Component, Debug)]
struct PrefabPartOf(Entity);

fn parse_placement(
    args: &CommandArgs,
    first: usize,
) -> Result<Transform, retreat_engine_api::CommandError> {
    let translation = Vec3::new(
        args.parse(first, "x")?,
        args.parse(first + 1, "y")?,
        args.parse(first + 2, "z")?,
    );
    let yaw_degrees: f32 = args.parse(first + 3, "yaw_degrees")?;
    if !(translation.is_finite() && yaw_degrees.is_finite()) {
        return Err(args.failure("position and yaw must be finite numbers"));
    }
    Ok(Transform::from_translation(translation)
        .with_rotation(Quat::from_rotation_y(yaw_degrees.to_radians())))
}

fn prefab_spawn_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(6)?;
    let name: String = args.parse(0, "name")?;
    let path: String = args.parse(1, "path")?;
    let transform = parse_placement(args, 2)?;
    place_prefab(
        world,
        args,
        &name,
        &path,
        transform,
        None,
        PrefabWait::HoldScript,
    )
}

fn prefab_spawn_in_background_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(6)?;
    let name: String = args.parse(0, "name")?;
    let path: String = args.parse(1, "path")?;
    let transform = parse_placement(args, 2)?;
    place_prefab(
        world,
        args,
        &name,
        &path,
        transform,
        None,
        PrefabWait::Background,
    )
}

fn prefab_replace_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(7)?;
    let placeholder: String = args.parse(0, "placeholder")?;
    let name: String = args.parse(1, "name")?;
    let path: String = args.parse(2, "path")?;
    let transform = parse_placement(args, 3)?;
    let placeholder = find_unique_entity_by_name(world, args, &placeholder)?;
    place_prefab(
        world,
        args,
        &name,
        &path,
        transform,
        Some(placeholder),
        PrefabWait::HoldScript,
    )
}

fn prefab_replace_in_background_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(7)?;
    let placeholder: String = args.parse(0, "placeholder")?;
    let name: String = args.parse(1, "name")?;
    let path: String = args.parse(2, "path")?;
    let transform = parse_placement(args, 3)?;
    let placeholder = find_unique_entity_by_name(world, args, &placeholder)?;
    place_prefab(
        world,
        args,
        &name,
        &path,
        transform,
        Some(placeholder),
        PrefabWait::Background,
    )
}

/// Holds the script until no prefab is loading (finished by `finish_prefab_load_waits`).
fn prefab_wait_loaded_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(0)?;
    let mut instances = world.query::<&PrefabInstance>();
    let loading = instances
        .iter(world)
        .any(|instance| instance.state == PrefabState::Loading);
    if loading {
        world.resource_mut::<PendingCommandWork>().start();
        world.resource_mut::<PrefabLoadWaits>().waiting += 1;
    }
    Ok(CommandOutcome::Continue)
}

/// Lets every `prefab.wait_loaded` go on once no prefab is loading (a failed one is despawned
/// and has failed the script already).
fn finish_prefab_load_waits(
    instances: Query<&PrefabInstance>,
    mut waits: ResMut<PrefabLoadWaits>,
    mut pending: ResMut<PendingCommandWork>,
) {
    if waits.waiting == 0
        || instances
            .iter()
            .any(|instance| instance.state == PrefabState::Loading)
    {
        return;
    }
    for _ in 0..waits.waiting {
        pending.finish();
    }
    waits.waiting = 0;
}

fn place_prefab(
    world: &mut World,
    args: &CommandArgs,
    name: &str,
    path: &str,
    transform: Transform,
    placeholder: Option<Entity>,
    wait: PrefabWait,
) -> CommandResult {
    if !path.to_ascii_lowercase().ends_with(PREFAB_FILE_SUFFIX) {
        return Err(args.failure(format!(
            "`{path}` is not a prefab; the file name must end in {PREFAB_FILE_SUFFIX}"
        )));
    }
    let location = resolve_asset_location(path, "prefab", &["json"], HAS_FILE_SYSTEM)
        .map_err(|message| args.failure(message))?;
    ensure_name_is_free(world, args, name)?;
    let drawn = !world.contains_resource::<crate::NothingDrawn>();
    let holds_script = wait == PrefabWait::HoldScript;
    let handle = drawn.then(|| {
        if holds_script {
            world.resource_mut::<PendingCommandWork>().start();
        }
        crate::asset_paths::load_asset::<Prefab>(
            world.resource::<AssetServer>(),
            location.clone().into_asset_path(),
            location.is_outside_asset_folder(),
        )
    });
    world.spawn((
        Name::new(name.to_string()),
        transform,
        Visibility::default(),
        PrefabInstance {
            state: if drawn {
                PrefabState::Loading
            } else {
                PrefabState::NotDrawn
            },
            handle,
            path: path.to_string(),
            placeholder,
            parts_waiting: 0,
            parts_spawned: false,
            part_files_arrived: 0,
            started: Instant::now(),
            holds_script,
        },
    ));
    Ok(CommandOutcome::Continue)
}

fn assert_prefab_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let name: String = args.parse(0, "name")?;
    let expected: String = args.parse(1, "state")?;
    if !["shown", "missing", "not_drawn"].contains(&expected.as_str()) {
        return Err(args.failure(format!(
            "state must be shown, missing or not_drawn, got `{expected}`"
        )));
    }
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let Some(instance) = world.get::<PrefabInstance>(entity) else {
        return Err(args.failure(format!("`{name}` is not a prefab")));
    };
    let actual = instance.state.word();
    if actual != expected {
        return Err(args.failure(format!(
            "prefab `{name}` ({}) is {actual}, expected {expected}",
            instance.path
        )));
    }
    Ok(CommandOutcome::Continue)
}

/// True when the load failed because the prefab file itself does not exist (natively a missing
/// file, in the browser an HTTP 404).
fn is_missing_file(error: &AssetLoadError) -> bool {
    matches!(
        error,
        AssetLoadError::AssetReaderError(AssetReaderError::NotFound(_))
    )
}

/// Moves every loading prefab on: spawns the parts once the file and all its models loaded,
/// keeps the placeholder when a replaced prefab's file is missing, fails the script otherwise.
fn advance_prefab_loads(
    mut instances: Query<(Entity, &Name, &mut PrefabInstance)>,
    prefabs: Res<Assets<Prefab>>,
    asset_server: Res<AssetServer>,
    mut commands: Commands,
    mut pending: ResMut<PendingCommandWork>,
) {
    for (entity, name, mut instance) in &mut instances {
        if instance.state != PrefabState::Loading || instance.parts_spawned {
            continue;
        }
        let Some(handle) = instance.handle.clone() else {
            continue;
        };
        match asset_server.load_state(handle.id()) {
            LoadState::Failed(error) => {
                if instance.placeholder.is_some() && is_missing_file(&error) {
                    info!(
                        "prefab `{name}`: `{}` does not exist, the placeholder stays",
                        instance.path
                    );
                    instance.state = PrefabState::Missing;
                    finish_load(&instance, &mut pending);
                } else {
                    let message = format!(
                        "prefab `{name}` could not load `{}`: {error}",
                        instance.path
                    );
                    fail_load(&instance, message, &mut pending, &mut commands);
                    commands.entity(entity).despawn();
                }
                continue;
            }
            LoadState::Loaded => {}
            LoadState::NotLoaded | LoadState::Loading => continue,
        }
        match asset_server.recursive_dependency_load_state(handle.id()) {
            RecursiveDependencyLoadState::Failed(error) => {
                let message = format!(
                    "prefab `{name}` (`{}`) has a part that could not load: {error}",
                    instance.path
                );
                fail_load(&instance, message, &mut pending, &mut commands);
                commands.entity(entity).despawn();
            }
            RecursiveDependencyLoadState::Loaded => {
                let Some(prefab) = prefabs.get(&handle) else {
                    continue;
                };
                for (scene, transform) in &prefab.parts {
                    commands.spawn((
                        WorldAssetRoot(scene.clone()),
                        *transform,
                        PrefabPartOf(entity),
                        ChildOf(entity),
                    ));
                }
                instance.parts_waiting = prefab.parts.len();
                instance.parts_spawned = true;
            }
            RecursiveDependencyLoadState::NotLoaded | RecursiveDependencyLoadState::Loading => {
                let Some(prefab) = prefabs.get(&handle) else {
                    continue;
                };
                let arrived = count_arrived_part_files(prefab, &asset_server);
                if arrived > instance.part_files_arrived {
                    instance.part_files_arrived = arrived;
                    pending.note_progress();
                }
            }
        }
    }
}

/// How many distinct part files of `prefab` have loaded themselves, whether or not their own
/// dependencies (textures) have. A part file arriving is progress even while a texture shared by
/// every part is still queued behind the other downloads (see the module documentation).
fn count_arrived_part_files(prefab: &Prefab, asset_server: &AssetServer) -> usize {
    let part_files: HashSet<AssetId<WorldAsset>> =
        prefab.parts.iter().map(|(scene, _)| scene.id()).collect();
    part_files
        .into_iter()
        .filter(|part_file| matches!(asset_server.load_state(*part_file), LoadState::Loaded))
        .count()
}

/// Counts a part whose scene is in the world; the last one shows the prefab, hides the
/// placeholder and lets the script go on.
fn count_ready_part(
    ready: On<WorldInstanceReady>,
    parts: Query<&PrefabPartOf>,
    mut instances: Query<(&Name, &mut PrefabInstance)>,
    mut visibilities: Query<&mut Visibility>,
    mut pending: ResMut<PendingCommandWork>,
) {
    let Ok(part) = parts.get(ready.entity) else {
        return;
    };
    let Ok((name, mut instance)) = instances.get_mut(part.0) else {
        return;
    };
    instance.parts_waiting = instance.parts_waiting.saturating_sub(1);
    if instance.parts_waiting > 0 || instance.state != PrefabState::Loading {
        return;
    }
    instance.state = PrefabState::Shown;
    if let Some(placeholder) = instance.placeholder
        && let Ok(mut visibility) = visibilities.get_mut(placeholder)
    {
        *visibility = Visibility::Hidden;
    }
    info!(
        "prefab `{name}` shown ({}) in {:.2} s",
        instance.path,
        instance.started.elapsed().as_secs_f32()
    );
    finish_load(&instance, &mut pending);
}

/// Called before a prefab entity is despawned on purpose (an art zone freed, `art_zones.rs`): a load
/// the script waits for stops being waited for, and a placeholder the prefab hid is shown again (its
/// box is all that is left of the look). Does nothing for an entity that is not a prefab.
pub(crate) fn forget_prefab(world: &mut World, entity: Entity) {
    let Some(instance) = world.get::<PrefabInstance>(entity) else {
        return;
    };
    let finishes_hold = instance.holds_script && instance.state == PrefabState::Loading;
    let shown_placeholder = (instance.state == PrefabState::Shown)
        .then_some(instance.placeholder)
        .flatten();
    if finishes_hold {
        world.resource_mut::<PendingCommandWork>().finish();
    }
    if let Some(placeholder) = shown_placeholder
        && let Some(mut visibility) = world.get_mut::<Visibility>(placeholder)
    {
        *visibility = Visibility::Inherited;
    }
}

/// A load ended well (shown, or a replacement's file missing): a held script goes on; a
/// background load counts as progress for a `prefab.wait_loaded` that may be waiting.
fn finish_load(instance: &PrefabInstance, pending: &mut PendingCommandWork) {
    if instance.holds_script {
        pending.finish();
    } else {
        pending.note_progress();
    }
}

/// A load failed: the script fails with `message`, whether it waited for this prefab or not
/// (broken art must never pass a check unnoticed).
fn fail_load(
    instance: &PrefabInstance,
    message: String,
    pending: &mut PendingCommandWork,
    commands: &mut Commands,
) {
    if instance.holds_script {
        pending.fail(message);
    } else {
        error!("{message}");
        commands.queue(move |world: &mut World| fail_running_script(world, message));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const ONE_PART: &str = r#"{"bounds_min": [0, 0, 0], "bounds_max": [1, 1, 1],
        "parts": [{"model": "../meshes/a.gltf", "translation": [1, 2, 3], "rotation": [0, 0, 0, 1], "scale": [1, 2, 1]}]}"#;

    #[test]
    fn a_valid_file_gives_its_parts_and_transforms() {
        let file = parse_prefab_file(ONE_PART.as_bytes()).unwrap();
        assert_eq!(file.parts.len(), 1);
        let transform = file.parts[0].transform();
        assert_eq!(transform.translation, Vec3::new(1.0, 2.0, 3.0));
        assert_eq!(transform.scale, Vec3::new(1.0, 2.0, 1.0));
    }

    #[test]
    fn broken_files_say_what_is_wrong() {
        let not_json = parse_prefab_file(b"hello").unwrap_err();
        assert!(not_json.contains("not a prefab file"), "{not_json}");
        let empty =
            parse_prefab_file(br#"{"bounds_min": [0,0,0], "bounds_max": [0,0,0], "parts": []}"#)
                .unwrap_err();
        assert_eq!(empty, "the prefab has no parts");
        let rotation =
            parse_prefab_file(ONE_PART.replace("[0, 0, 0, 1]", "[0, 0, 0, 2]").as_bytes())
                .unwrap_err();
        assert!(rotation.contains("unit quaternion"), "{rotation}");
        let mirrored =
            parse_prefab_file(ONE_PART.replace("[1, 2, 1]", "[1, -2, 1]").as_bytes()).unwrap_err();
        assert!(
            mirrored.contains("every axis must be positive"),
            "{mirrored}"
        );
        let model = parse_prefab_file(ONE_PART.replace("a.gltf", "a.fbx").as_bytes()).unwrap_err();
        assert!(model.contains("is not a .gltf or .glb file"), "{model}");
    }

    #[test]
    fn part_models_resolve_next_to_the_prefab_file() {
        let base = AssetPath::parse("licensed://town/prefabs/house.prefab.json");
        let model = base.resolve_embed(&AssetPath::parse("../meshes/wall.gltf"));
        assert_eq!(model, AssetPath::parse("licensed://town/meshes/wall.gltf"));
    }
}
