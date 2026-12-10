//! Draws with the contract's `UiTheme` (`retreat_engine_api/src/ui_theme.rs`): loads its fonts
//! and gives every UI file the same helpers, so the same kind of thing is always framed the same
//! way: [`theme_font`] (a text's font and size by role), [`framed_node`] and [`insert_frame`] (a
//! box's border, corners, fill or gradient, outline and shadow), [`insert_text_shadow`], and
//! [`UiThemeAssets::art`] (a frame art image, the contract's `ui_art.rs`).
//!
//! The helpers add nothing for a look that draws nothing (zero widths, `None`), so the default
//! theme builds exactly the entities and pixels the engine drew before themes (checked by
//! comparing the engine's verify pictures before and after, 2026-12-09).
//!
//! Fonts and art: `UiThemeAssets` holds the loaded handles; they are loaded again when the theme
//! changes. A snapshot waits until they are loaded (`snapshot.rs`, [`theme_assets_status`]), so a
//! picture never shows text in Bevy's fallback font or a frame without its art. Commands:
//! `assert.ui_fonts_loaded` (fonts and art) and `ui.wait_theme_loaded`, which holds the script (no
//! tick runs) until they are loaded, failing only after `PENDING_WORK_TIMEOUT` of wall-clock time
//! (added 2026-12-10: the engine's browser `ui_theme.cmds` waited with `wait_until 600
//! assert.ui_fonts_loaded`, and a page drawing fast frames on a busy PC ran its 600 ticks before
//! the files arrived; a tick count is no measure of a download).

use bevy::prelude::*;
use bevy::text::FontWeight;
use bevy::ui::widget::NodeImageMode;
use retreat_engine_api::{
    AppCommandExt, CommandArgs, CommandOutcome, CommandResult, UiFrameArt, UiFrameLook, UiTheme,
};

use crate::PendingCommandWork;

use crate::asset_paths::{load_asset, resolve_asset_location};
use crate::platform::HAS_FILE_SYSTEM;

/// Which font a text uses.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum FontRole {
    /// Titles of panels, menus and windows (`UiTheme::title_font`).
    Title,
    /// Everything else (`UiTheme::body_font`).
    Body,
}

/// The loaded fonts (`None`: Bevy's built-in font) and art images of the current theme.
/// Every UI that draws text rebuilds when this changes as well as when [`UiTheme`] changes: a
/// command sets the theme in `FixedUpdate`, after this frame's `load_theme_fonts` (`PreUpdate`), so
/// the fonts follow one frame later (found 2026-12-09: switching back to the default theme kept the
/// old font).
#[derive(Resource, Default, Debug)]
pub(crate) struct UiThemeAssets {
    /// The theme the handles were loaded for (reloaded when it changes).
    loaded_for: Option<(Option<&'static str>, Option<&'static str>)>,
    title: Option<(&'static str, Handle<Font>)>,
    body: Option<(&'static str, Handle<Font>)>,
    /// The art paths the images were loaded for (reloaded when the theme names others).
    art_for: Option<Vec<&'static str>>,
    art: Vec<(&'static str, Handle<Image>)>,
}

impl UiThemeAssets {
    /// The image node that draws `art` (a 9-slice, or the whole image stretched for slice 0), or
    /// `None` without art or before the theme's images were asked for (an app without images).
    pub(crate) fn art(&self, art: Option<UiFrameArt>) -> Option<ImageNode> {
        let art = art?;
        let (_, handle) = self.art.iter().find(|(path, _)| *path == art.image)?;
        let mode = if art.slice > 0.0 {
            NodeImageMode::Sliced(TextureSlicer {
                border: BorderRect::all(art.slice),
                center_scale_mode: SliceScaleMode::Stretch,
                sides_scale_mode: SliceScaleMode::Stretch,
                max_corner_scale: 1.0,
            })
        } else {
            NodeImageMode::Stretch
        };
        Some(ImageNode::new(handle.clone()).with_mode(mode))
    }

    /// Adds `art`'s image node to a node (nothing without art).
    pub(crate) fn insert_art(&self, entity: &mut EntityCommands, art: Option<UiFrameArt>) {
        if let Some(image) = self.art(art) {
            entity.insert(image);
        }
    }
}

/// The theme and its loaded fonts, for a system that draws UI.
#[derive(bevy::ecs::system::SystemParam)]
pub(crate) struct ThemeLook<'w> {
    pub(crate) theme: Res<'w, UiTheme>,
    pub(crate) fonts: Res<'w, UiThemeAssets>,
}

impl ThemeLook<'_> {
    /// Whether the theme or its loaded fonts changed since the system last ran: what must be drawn
    /// again (see [`UiThemeAssets`] for why both).
    pub(crate) fn changed(&self) -> bool {
        self.theme.is_changed() || self.fonts.is_changed()
    }
}

/// Adds the theme resource, its fonts and `assert.ui_fonts_loaded`.
pub(crate) struct UiThemePlugin;

impl Plugin for UiThemePlugin {
    fn build(&self, app: &mut App) {
        app.init_resource::<UiTheme>()
            .init_resource::<UiThemeAssets>()
            .register_command(
                "assert.ui_fonts_loaded",
                "assert.ui_fonts_loaded",
                assert_fonts_loaded_command,
            )
            .init_resource::<ThemeLoadWaits>()
            .register_command(
                "ui.wait_theme_loaded",
                "ui.wait_theme_loaded",
                wait_theme_loaded_command,
            )
            .add_systems(Update, finish_theme_load_waits)
            // Before `Update`, where every UI is built, so new text gets the theme's font.
            .add_systems(PreUpdate, (load_theme_fonts, load_theme_art));
    }

    /// A theme a game inserted while adding its plugins is checked once they are all added.
    fn finish(&self, app: &mut App) {
        let problems = app.world().resource::<UiTheme>().problems();
        assert!(
            problems.is_empty(),
            "invalid UiTheme (fix the game's theme): {}",
            problems.join("; ")
        );
    }
}

/// Adds [`UiThemePlugin`] once; every plugin that draws UI calls it (tests add them alone).
pub(crate) fn ensure_ui_theme(app: &mut App) {
    if !app.is_plugin_added::<UiThemePlugin>() {
        app.add_plugins(UiThemePlugin);
    }
}

/// Loads the theme's fonts when the theme names other fonts than those loaded.
fn load_theme_fonts(
    theme: Res<UiTheme>,
    mut fonts: ResMut<UiThemeAssets>,
    asset_server: Option<Res<AssetServer>>,
    font_store: Option<Res<Assets<Font>>>,
) {
    let wanted = (theme.title_font, theme.body_font);
    if fonts.loaded_for == Some(wanted) {
        return;
    }
    fonts.loaded_for = Some(wanted);
    // An app without assets or without text (a test app, a simulation-only process) draws no UI
    // text, so it loads no font; asking for a handle there panics (found 2026-12-09:
    // Dungeon-Crawler's network tests build apps without `Font`).
    let (Some(asset_server), Some(_)) = (asset_server, font_store) else {
        return;
    };
    let load = |path: Option<&'static str>| {
        let path = path?;
        match resolve_asset_location(path, "font", &["ttf", "otf"], HAS_FILE_SYSTEM) {
            Ok(location) => {
                let outside = location.is_outside_asset_folder();
                Some((
                    path,
                    load_asset::<Font>(&asset_server, location.into_asset_path(), outside),
                ))
            }
            Err(problem) => {
                error!("UiTheme font: {problem}");
                None
            }
        }
    };
    fonts.title = load(theme.title_font);
    fonts.body = load(theme.body_font);
}

/// Loads the theme's art images when the theme names other images than those loaded.
fn load_theme_art(
    theme: Res<UiTheme>,
    mut assets: ResMut<UiThemeAssets>,
    asset_server: Option<Res<AssetServer>>,
    image_store: Option<Res<Assets<Image>>>,
) {
    let wanted = theme.art.image_paths();
    if assets.art_for.as_ref() == Some(&wanted) {
        return;
    }
    // Like fonts: an app that draws nothing loads nothing.
    let (Some(asset_server), Some(_)) = (asset_server, image_store) else {
        assets.art_for = Some(wanted);
        return;
    };
    let mut loaded = Vec::new();
    for path in &wanted {
        match resolve_asset_location(path, "image", &["png"], HAS_FILE_SYSTEM) {
            Ok(location) => {
                let outside = location.is_outside_asset_folder();
                loaded.push((
                    *path,
                    load_asset::<Image>(&asset_server, location.into_asset_path(), outside),
                ));
            }
            Err(problem) => error!("UiTheme art: {problem}"),
        }
    }
    assets.art = loaded;
    assets.art_for = Some(wanted);
}

/// Whether the theme's fonts and art can be drawn: `Ok(true)` loaded (or none asked for), `Ok(false)` still
/// loading, `Err` a font failed, naming it.
pub(crate) fn theme_assets_status(world: &World) -> Result<bool, String> {
    let Some(fonts) = world.get_resource::<UiThemeAssets>() else {
        return Ok(true);
    };
    let Some(asset_server) = world.get_resource::<AssetServer>() else {
        return Ok(true);
    };
    if !world.contains_resource::<Assets<Font>>() {
        // No text is drawn in this app, so no font is needed (`load_theme_fonts`).
        return Ok(true);
    }
    let theme = world.resource::<UiTheme>();
    if fonts.loaded_for != Some((theme.title_font, theme.body_font))
        || fonts.art_for.as_ref() != Some(&theme.art.image_paths())
    {
        // `load_theme_fonts` or `load_theme_art` has not run for this theme yet.
        return Ok(theme.font_paths().is_empty() && theme.art.image_paths().is_empty());
    }
    let mut all_loaded = true;
    let font_handles = fonts.title.iter().chain(fonts.body.iter());
    let handles = font_handles
        .map(|(path, handle)| ("font", *path, handle.id().untyped()))
        .chain(
            fonts
                .art
                .iter()
                .map(|(path, handle)| ("art image", *path, handle.id().untyped())),
        );
    for (kind, path, id) in handles {
        match asset_server.load_state(id) {
            bevy::asset::LoadState::Loaded => {}
            bevy::asset::LoadState::Failed(error) => {
                return Err(format!(
                    "the UI theme's {kind} `{path}` failed to load ({error}); put the file in the \
                     game's assets folder or fix UiTheme"
                ));
            }
            _ => all_loaded = false,
        }
    }
    Ok(all_loaded)
}

/// `assert.ui_fonts_loaded`: the theme's fonts and art are loaded.
fn assert_fonts_loaded_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(0)?;
    match theme_assets_status(world) {
        Ok(true) => Ok(CommandOutcome::Continue),
        Ok(false) => Err(args.failure("the UI theme's fonts or art are still loading")),
        Err(message) => Err(args.failure(message)),
    }
}

/// How many `ui.wait_theme_loaded` lines are waiting (each started one piece of
/// `PendingCommandWork`, finished once the theme's fonts and art are loaded).
#[derive(Resource, Debug, Default)]
struct ThemeLoadWaits {
    waiting: u32,
}

/// `ui.wait_theme_loaded`: holds the script until the theme's fonts and art are loaded (finished
/// by `finish_theme_load_waits`); fails at once when one failed to load.
fn wait_theme_loaded_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(0)?;
    match theme_assets_status(world) {
        Ok(true) => {}
        Ok(false) => {
            world.resource_mut::<PendingCommandWork>().start();
            world.resource_mut::<ThemeLoadWaits>().waiting += 1;
        }
        Err(message) => return Err(args.failure(message)),
    }
    Ok(CommandOutcome::Continue)
}

/// Lets every `ui.wait_theme_loaded` go on once the theme's fonts and art are loaded, or fails
/// the script naming the file that failed.
fn finish_theme_load_waits(world: &mut World) {
    let waiting = world.resource::<ThemeLoadWaits>().waiting;
    if waiting == 0 {
        return;
    }
    let status = theme_assets_status(world);
    let mut pending = world.resource_mut::<PendingCommandWork>();
    match status {
        Ok(false) => return,
        Ok(true) => (0..waiting).for_each(|_| pending.finish()),
        Err(message) => (0..waiting).for_each(|_| pending.fail(message.clone())),
    }
    world.resource_mut::<ThemeLoadWaits>().waiting = 0;
}

/// The font of a text of `role` at `size` pixels. Without a theme font it is exactly
/// `TextFont::from_font_size(size)`, the font the engine always used.
pub(crate) fn theme_font(
    theme: &UiTheme,
    fonts: &UiThemeAssets,
    role: FontRole,
    size: f32,
) -> TextFont {
    let font = TextFont::from_font_size(size);
    match role {
        FontRole::Title => match &fonts.title {
            Some((_, handle)) => font
                .with_font(handle.clone())
                .with_font_weight(FontWeight(theme.title_weight.round() as u16)),
            None => font,
        },
        FontRole::Body => match &fonts.body {
            Some((_, handle)) => font.with_font(handle.clone()),
            None => font,
        },
    }
}

/// `node` with the frame's border width and rounded corners (unchanged when both are 0).
pub(crate) fn framed_node(look: &UiFrameLook, node: Node) -> Node {
    with_border(node, look.border_width, look.radius)
}

/// `node` with a border of `width` and corners of `radius` (unchanged when both are 0).
pub(crate) fn with_border(mut node: Node, width: f32, radius: f32) -> Node {
    if width > 0.0 {
        node.border = UiRect::all(px(width));
    }
    if radius > 0.0 {
        node.border_radius = BorderRadius::all(px(radius));
    }
    node
}

/// Adds the frame's fill (flat or gradient), border color, outline, shadow and art (`image`, from
/// [`UiThemeAssets::art`]) to a node built with [`framed_node`]. A flat look without art adds
/// only its `BackgroundColor`.
pub(crate) fn insert_frame(
    entity: &mut EntityCommands,
    look: &UiFrameLook,
    image: Option<ImageNode>,
) {
    insert_fill(entity, look.fill, look.fill_bottom);
    if let Some(image) = image {
        entity.insert(image);
    }
    if look.border_width > 0.0 {
        entity.insert(BorderColor::all(look.border));
    }
    insert_outline(entity, look.outline, look.outline_width);
    if let Some(shadow) = look.shadow {
        entity.insert(BoxShadow::new(shadow, px(0.0), px(3.0), px(1.0), px(6.0)));
    }
}

/// A flat fill, or a top-to-bottom gradient when `bottom` is given.
pub(crate) fn insert_fill(entity: &mut EntityCommands, top: Color, bottom: Option<Color>) {
    match bottom {
        Some(bottom) => {
            entity.insert(BackgroundGradient::from(LinearGradient::to_bottom(vec![
                ColorStop::new(top, percent(0)),
                ColorStop::new(bottom, percent(100)),
            ])));
        }
        None => {
            entity.insert(BackgroundColor(top));
        }
    }
}

/// A line of `width` just outside the node's border (nothing for 0).
pub(crate) fn insert_outline(entity: &mut EntityCommands, color: Color, width: f32) {
    if width > 0.0 {
        entity.insert(Outline::new(px(width), px(0.0), color));
    }
}

/// A 1 px shadow under text drawn over the world, when the theme has one.
pub(crate) fn insert_text_shadow(entity: &mut EntityCommands, theme: &UiTheme) {
    if let Some(color) = theme.text_shadow {
        entity.insert(TextShadow {
            offset: Vec2::new(1.0, 1.0),
            color,
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{CommandScript, RetreatCommandsPlugin};
    use bevy::text::FontLoader;

    /// Runs `script` with `theme` and the sandbox's assets (which hold the demo theme's fonts);
    /// returns the script's failure, if any.
    fn run_with_theme(theme: UiTheme, script: &str) -> Option<String> {
        run_with_theme_in(theme, script, true)
    }

    /// As [`run_with_theme`]; `with_text` false builds an app without the `Font` asset type.
    fn run_with_theme_in(theme: UiTheme, script: &str, with_text: bool) -> Option<String> {
        let mut app = App::new();
        app.add_plugins((
            MinimalPlugins,
            AssetPlugin {
                file_path: "../../sandbox/assets".to_string(),
                ..default()
            },
        ));
        if with_text {
            app.init_asset::<Font>().init_asset_loader::<FontLoader>();
        }
        app.add_plugins(RetreatCommandsPlugin {
            seed: 0,
            command_script: Some(CommandScript::from_text("test.cmds", script)),
        })
        .insert_resource(theme);
        ensure_ui_theme(&mut app);
        for _ in 0..2000 {
            app.update();
            if app.should_exit().is_some() {
                return app
                    .world()
                    .resource::<CommandScript>()
                    .failure()
                    .map(String::from);
            }
            std::thread::sleep(std::time::Duration::from_millis(1));
        }
        panic!("the script did not finish");
    }

    #[test]
    fn the_default_theme_needs_no_font() {
        let failure = run_with_theme(UiTheme::default(), "assert.ui_fonts_loaded\nquit\n");
        assert_eq!(failure, None);
    }

    #[test]
    fn a_themes_fonts_load_before_the_assert_passes() {
        let theme = UiTheme {
            title_font: Some("fonts/Cinzel.ttf"),
            body_font: Some("fonts/AlegreyaSans-Medium.ttf"),
            ..default()
        };
        let failure = run_with_theme(theme, "wait_until 1500 assert.ui_fonts_loaded\nquit\n");
        assert_eq!(failure, None);
    }

    #[test]
    fn wait_theme_loaded_holds_the_script_until_the_fonts_are_loaded() {
        let theme = UiTheme {
            title_font: Some("fonts/Cinzel.ttf"),
            body_font: Some("fonts/AlegreyaSans-Medium.ttf"),
            ..default()
        };
        // No `wait_until`: the next line runs only once the fonts are in.
        let failure = run_with_theme(
            theme,
            "ui.wait_theme_loaded\nassert.ui_fonts_loaded\nquit\n",
        );
        assert_eq!(failure, None);
    }

    #[test]
    fn wait_theme_loaded_fails_naming_a_missing_font() {
        let theme = UiTheme {
            body_font: Some("fonts/Nowhere.ttf"),
            ..default()
        };
        let failure = run_with_theme(theme, "wait 1\nui.wait_theme_loaded\nquit\n")
            .expect("a missing font must fail the script");
        assert!(failure.contains("fonts/Nowhere.ttf"), "{failure}");
    }

    #[test]
    fn an_app_without_text_loads_no_font_and_needs_none() {
        let theme = UiTheme {
            title_font: Some("fonts/Cinzel.ttf"),
            body_font: Some("fonts/AlegreyaSans-Medium.ttf"),
            ..default()
        };
        let failure = run_with_theme_in(
            theme,
            "wait 3
assert.ui_fonts_loaded
quit
",
            false,
        );
        assert_eq!(failure, None);
    }

    #[test]
    fn a_missing_font_fails_naming_it() {
        let theme = UiTheme {
            body_font: Some("fonts/Nowhere.ttf"),
            ..default()
        };
        let failure = run_with_theme(theme, "wait_until 1500 assert.ui_fonts_loaded\nquit\n")
            .expect("a missing font must fail the script");
        assert!(failure.contains("fonts/Nowhere.ttf"), "{failure}");
    }
}
