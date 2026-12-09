//! A demo of UI themes (2026-12-09): `sandbox.ui_theme demo` inserts a theme that uses every part of
//! [`UiTheme`] (two fonts, gradient and bordered frames with shadows and header bands, bordered
//! buttons and fields, bordered items and a tooltip framed in the item's color, tinted HUD panels,
//! framed bars with a shine, a framed map); `sandbox.ui_theme art` the same with frame art on every
//! part ([`UiArt`]); `sandbox.ui_theme default` puts the engine's default back. Checked by
//! `scripts/verify/ui_theme.cmds`. The fonts and the art are copies of Dungeon-Crawler's
//! (`sandbox/assets/fonts/`, OFL; `sandbox/assets/ui/`, CC0; both credited in
//! `sandbox/assets/CREDITS.md`).

use bevy::prelude::*;
use retreat_engine_api::{
    AppCommandExt, CommandArgs, CommandOutcome, CommandResult, UiArt, UiButtonLook, UiFieldLook,
    UiFrameArt, UiFrameLook, UiGridLook, UiHudLook, UiLoadingLook, UiTheme,
};

pub struct UiThemeDemoPlugin;

impl Plugin for UiThemeDemoPlugin {
    fn build(&self, app: &mut App) {
        app.register_command(
            "sandbox.ui_theme",
            "sandbox.ui_theme <demo|art|default>",
            ui_theme_command,
        );
    }
}

/// `sandbox.ui_theme <demo|art|default>`: replaces the UI theme.
fn ui_theme_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "theme")?;
    let theme = match name.as_str() {
        "demo" => demo_theme(),
        "art" => art_theme(),
        "default" => UiTheme::default(),
        other => {
            return Err(args.failure(format!(
                "unknown theme `{other}`: use `demo`, `art` or `default`"
            )));
        }
    };
    world.insert_resource(theme);
    Ok(CommandOutcome::Continue)
}

fn hex(rgb: u32) -> Color {
    Color::srgb_u8((rgb >> 16) as u8, (rgb >> 8) as u8, rgb as u8)
}

/// Dark wood, bronze edges, gold titles: every field set, so the check shows each one.
pub fn demo_theme() -> UiTheme {
    let bronze = hex(0x8A6A3B);
    let gold = hex(0xC9A35A);
    let dark = hex(0x0B0806);
    let frame = UiFrameLook {
        fill: hex(0x2A2119).with_alpha(0.96),
        fill_bottom: Some(hex(0x1A130E).with_alpha(0.96)),
        border: bronze,
        border_width: 2.0,
        outline: dark,
        outline_width: 1.0,
        radius: 3.0,
        shadow: Some(Color::srgba(0.0, 0.0, 0.0, 0.6)),
        header: Some(hex(0x3A2C1F)),
    };
    UiTheme {
        title_font: Some("fonts/Cinzel.ttf"),
        body_font: Some("fonts/AlegreyaSans-Medium.ttf"),
        title_weight: 700.0,
        title_color: hex(0xE8C877),
        title_size: 20.0,
        corner_title_size: 17.0,
        text_color: hex(0xE6DCC8),
        text_shadow: Some(Color::srgba(0.0, 0.0, 0.0, 0.85)),
        menu: frame,
        window: frame,
        tooltip: UiFrameLook {
            fill: hex(0x15100C).with_alpha(0.97),
            fill_bottom: None,
            header: None,
            ..frame
        },
        button: UiButtonLook {
            fill: hex(0x4A3826),
            hovered: hex(0x5E4830),
            pressed: hex(0x241A12),
            fill_bottom: Some(hex(0x2E2218)),
            border: bronze,
            border_hovered: gold,
            border_width: 1.0,
            radius: 2.0,
            text: hex(0xF0E2C0),
            text_size: 16.0,
            title_font: true,
        },
        field: UiFieldLook {
            fill: hex(0x15100C),
            focused: hex(0x221911),
            border: hex(0x5A4426),
            focused_border: gold,
            border_width: 1.0,
            radius: 2.0,
            text: hex(0xE6DCC8),
            placeholder: hex(0x9C8F7A),
        },
        grid: UiGridLook {
            cell: hex(0x1A140F),
            line: hex(0x3E3022),
            slot: hex(0x1A140F),
            slot_border: hex(0x5A4426),
            slot_border_width: 1.0,
            slot_label: hex(0x9C8F7A),
            footer: hex(0xE8C877),
            scroll_track: hex(0x15100C),
            scroll_thumb: bronze,
            item_fill_alpha: 0.3,
            item_border_width: 2.0,
            tooltip_border_from_title: true,
        },
        hud: UiHudLook {
            panel_tint: Some(hex(0x1E1712)),
            panel_min_alpha: 0.8,
            panel_border: bronze.with_alpha(0.7),
            panel_border_width: 1.0,
            panel_radius: 3.0,
            box_background: hex(0x15100C).with_alpha(0.85),
            bar_border: bronze,
            bar_border_width: 1.0,
            bar_radius: 2.0,
            bar_shine: Some(Color::srgba(1.0, 1.0, 1.0, 0.18)),
            bar_text: hex(0xF4ECD8),
            map_border: bronze,
            map_border_width: 3.0,
            box_outline: dark,
            box_outline_width: 1.0,
            badge_fill: hex(0x2A2119),
            badge_border: hex(0xC9A35A),
            badge_border_width: 2.0,
            badge_text_share: 0.42,
        },
        loading: UiLoadingLook {
            fill: hex(0x120D09),
            text: hex(0xE8C877),
            text_size: 30.0,
        },
        art: UiArt::default(),
    }
}

/// The demo theme with frame art on every part (the images and slices of Dungeon-Crawler's
/// `assets/ui/ui_art.json`). Button corners match the art's round silhouette (3 px).
pub fn art_theme() -> UiTheme {
    let art = |name: &'static str, slice: f32| Some(UiFrameArt::new(name, slice));
    let mut theme = demo_theme();
    theme.button.radius = 3.0;
    theme.art = UiArt {
        menu: art("ui/window.png", 12.0),
        header: art("ui/header.png", 12.0),
        window: art("ui/window.png", 12.0),
        tooltip: art("ui/tooltip.png", 10.0),
        button: art("ui/button.png", 8.0),
        button_hovered: art("ui/button_hovered.png", 8.0),
        button_pressed: art("ui/button_pressed.png", 8.0),
        cell: art("ui/cell.png", 5.0),
        slot: art("ui/slot.png", 8.0),
        hud_panel: art("ui/hud_panel.png", 8.0),
        stack: art("ui/stack.png", 6.0),
        bar_fill: art("ui/bar_fill.png", 0.0),
        badge: art("ui/badge.png", 9.0),
        map: art("ui/map.png", 22.0),
    };
    theme
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_demo_themes_are_valid_and_their_files_are_in_the_assets() {
        for theme in [demo_theme(), art_theme()] {
            assert!(theme.problems().is_empty(), "{:?}", theme.problems());
            let assets = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("assets");
            for path in theme
                .font_paths()
                .into_iter()
                .chain(theme.art.image_paths())
            {
                assert!(assets.join(path).is_file(), "missing file {path}");
            }
        }
        assert_eq!(art_theme().art.image_paths().len(), 13);
    }
}
