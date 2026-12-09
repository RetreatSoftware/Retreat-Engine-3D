//! How every UI the engine draws looks: fonts, colors, frames (borders, rounded corners, shadows,
//! gradients) of panels, buttons, text fields, item windows, tooltips, HUD panels, bars, maps and
//! the loading screen. A game inserts its own [`UiTheme`] resource (Dungeon-Crawler's medieval
//! look, 2026-12-09); without one the engine draws [`UiTheme::default`], which is exactly the look
//! from before themes existed (pictures byte-identical), so other games are unchanged.
//!
//! What a theme does not decide: where things go (the pure layouts in `ui_panel.rs`, `ui_hud.rs`,
//! `ui_grid.rs`), and the colors a module gives its own content (a chat channel's text color, an
//! item's rarity color, a bar's fill). Those stay the module's; the theme only frames them. Two
//! rules combine both, as pure functions with tests: [`hud_panel_fill`] (a theme may tint the
//! modules' HUD panels and keep their opacity) and [`item_tile_colors`] / [`tooltip_border`] (an
//! item's own color may become its border).
//!
//! Fonts are asset paths (`fonts/<file>.ttf`, in the game's assets); `None` keeps Bevy's built-in
//! monospaced font. Snapshots wait until a theme's fonts are loaded (engine `ui_theme.rs`), so a
//! picture never shows text in the wrong font or no text. Frame art (images over the frames:
//! carved corners, rims, recessed cells) is [`UiArt`] in `ui_art.rs`.

use bevy::prelude::*;

use crate::UiArt;

/// A box drawn behind content: its fill (flat, or a top-to-bottom gradient), its border, a thin
/// outline outside the border, rounded corners and a drop shadow. Zero widths and `None` draw
/// nothing, so [`UiFrameLook::flat`] is a plain colored rectangle.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UiFrameLook {
    /// Fill at the top (the whole fill when `fill_bottom` is `None`).
    pub fill: Color,
    /// Fill at the bottom of a vertical gradient; `None` for a flat fill.
    pub fill_bottom: Option<Color>,
    pub border: Color,
    /// Border width in pixels, inside the box (0: none).
    pub border_width: f32,
    /// A line just outside the border (a dark edge that separates the frame from the world).
    pub outline: Color,
    /// Outline width in pixels (0: none).
    pub outline_width: f32,
    /// Corner radius in pixels (0: square).
    pub radius: f32,
    /// A soft shadow under the box; `None` for none.
    pub shadow: Option<Color>,
    /// A band behind a window's or menu's title (`None`: the title stands on the fill).
    pub header: Option<Color>,
}

impl UiFrameLook {
    /// A plain rectangle of one color: no border, outline, corners, shadow or header band.
    pub const fn flat(fill: Color) -> Self {
        Self {
            fill,
            fill_bottom: None,
            border: Color::NONE,
            border_width: 0.0,
            outline: Color::NONE,
            outline_width: 0.0,
            radius: 0.0,
            shadow: None,
            header: None,
        }
    }
}

/// Panel buttons.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UiButtonLook {
    pub fill: Color,
    pub hovered: Color,
    pub pressed: Color,
    /// Fill at the bottom of a vertical gradient over each state's fill (`None`: flat). Drawn
    /// only for the normal state, so hover and press read as a clear change.
    pub fill_bottom: Option<Color>,
    pub border: Color,
    /// Border while hovered or pressed.
    pub border_hovered: Color,
    pub border_width: f32,
    pub radius: f32,
    pub text: Color,
    pub text_size: f32,
    /// Labels in the title font (`UiTheme::title_font`) instead of the body font.
    pub title_font: bool,
}

/// One-line text fields.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UiFieldLook {
    pub fill: Color,
    pub focused: Color,
    pub border: Color,
    pub focused_border: Color,
    pub border_width: f32,
    pub radius: f32,
    pub text: Color,
    pub placeholder: Color,
}

/// Inside item windows.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UiGridLook {
    pub cell: Color,
    /// The opaque lines between cells (the cell area's own background, seen in the gaps).
    pub line: Color,
    pub slot: Color,
    /// Border of an equipment slot (0 width: none).
    pub slot_border: Color,
    pub slot_border_width: f32,
    pub slot_label: Color,
    pub footer: Color,
    pub scroll_track: Color,
    pub scroll_thumb: Color,
    /// How much of an item's own color fills its cells (1: all of it, as before themes).
    pub item_fill_alpha: f32,
    /// An item's own color drawn as a border of this width around its cells (0: none).
    pub item_border_width: f32,
    /// The tooltip's border takes the color of its first line (the item's name, in its rarity
    /// color) instead of `UiTheme::tooltip.border`.
    pub tooltip_border_from_title: bool,
}

/// HUD panels, bars and maps.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UiHudLook {
    /// Replaces the hue of every module's HUD panel color, keeping the module's opacity
    /// ([`hud_panel_fill`]); `None` draws the module's color.
    pub panel_tint: Option<Color>,
    /// The least opacity of a tinted HUD panel (a module's faint panel over a bright sky reads as
    /// grey, not as the tint); 0 keeps the module's opacity.
    pub panel_min_alpha: f32,
    pub panel_border: Color,
    pub panel_border_width: f32,
    pub panel_radius: f32,
    /// Behind a bar or map whose style has no panel color.
    pub box_background: Color,
    pub bar_border: Color,
    pub bar_border_width: f32,
    pub bar_radius: f32,
    /// A lighter band over the top half of a bar's fill (a shine), or `None`.
    pub bar_shine: Option<Color>,
    pub bar_text: Color,
    pub map_border: Color,
    pub map_border_width: f32,
    /// A dark edge outside a bar's or map's border (0: none).
    pub box_outline: Color,
    pub box_outline_width: f32,
    /// A stack of bars (`HudKind::Bar::stack`): one frame of `bar_border` around the bars over
    /// `box_background`; each bar inside draws no border of its own.
    /// A badge (`HudKind::Badge`): the diamond's fill, border and its text's size as a share of the
    /// badge's size (the text is in the title font, in the widget's style color).
    pub badge_fill: Color,
    pub badge_border: Color,
    pub badge_border_width: f32,
    pub badge_text_share: f32,
}

/// The art loading screen.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UiLoadingLook {
    pub fill: Color,
    pub text: Color,
    pub text_size: f32,
}

/// The look of every UI the engine draws (a resource; see the module docs).
#[derive(Resource, Clone, Debug, PartialEq)]
pub struct UiTheme {
    /// Font of titles (panel, window and menu titles), an asset path; `None`: Bevy's built-in font.
    pub title_font: Option<&'static str>,
    /// Font of everything else (buttons unless `button.title_font`, fields, HUD, tooltips).
    pub body_font: Option<&'static str>,
    /// Weight of title text, 100 to 900 (only variable fonts change; 400 is regular).
    pub title_weight: f32,
    pub title_color: Color,
    /// Size of centered menu titles.
    pub title_size: f32,
    /// Size of the titles of panels at a top corner (narrower than a menu: a long title must fit
    /// one line). With a `menu.header` band the title stands on its own small band (a plaque), so
    /// it reads over the world.
    pub corner_title_size: f32,
    pub text_color: Color,
    /// A 1 px shadow under text drawn over the world (HUD lines, bar labels, corner titles);
    /// `None`: no shadow.
    pub text_shadow: Option<Color>,
    /// Behind a centered menu (pause menu, login).
    pub menu: UiFrameLook,
    /// Item windows (bag, equipment, chest, vendor).
    pub window: UiFrameLook,
    pub tooltip: UiFrameLook,
    pub button: UiButtonLook,
    pub field: UiFieldLook,
    pub grid: UiGridLook,
    pub hud: UiHudLook,
    pub loading: UiLoadingLook,
    /// Images over the frames (`ui_art.rs`); all `None` by default.
    pub art: UiArt,
}

impl Default for UiTheme {
    /// The engine's look before themes (2026-12-09): every number here was a constant in the
    /// engine's UI files. Keep it so: games without a theme must draw byte-identical pictures.
    fn default() -> Self {
        Self {
            title_font: None,
            body_font: None,
            title_weight: 400.0,
            title_color: Color::WHITE,
            title_size: 20.0,
            corner_title_size: 20.0,
            text_color: Color::WHITE,
            text_shadow: None,
            menu: UiFrameLook::flat(Color::srgb(0.07, 0.08, 0.10)),
            window: UiFrameLook::flat(Color::srgba(0.08, 0.09, 0.11, 0.92)),
            tooltip: UiFrameLook::flat(Color::srgba(0.03, 0.03, 0.04, 0.95)),
            button: UiButtonLook {
                fill: Color::srgb(0.16, 0.17, 0.20),
                hovered: Color::srgb(0.25, 0.27, 0.32),
                pressed: Color::srgb(0.35, 0.45, 0.65),
                fill_bottom: None,
                border: Color::NONE,
                border_hovered: Color::NONE,
                border_width: 0.0,
                radius: 0.0,
                text: Color::WHITE,
                text_size: 16.0,
                title_font: false,
            },
            field: UiFieldLook {
                fill: Color::srgb(0.08, 0.09, 0.11),
                focused: Color::srgb(0.12, 0.14, 0.20),
                border: Color::NONE,
                focused_border: Color::NONE,
                border_width: 0.0,
                radius: 0.0,
                text: Color::WHITE,
                placeholder: Color::srgb(0.55, 0.57, 0.62),
            },
            grid: UiGridLook {
                cell: Color::srgb(0.17, 0.18, 0.21),
                line: Color::srgb(0.34, 0.36, 0.41),
                slot: Color::srgb(0.20, 0.21, 0.25),
                slot_border: Color::NONE,
                slot_border_width: 0.0,
                slot_label: Color::srgb(0.55, 0.56, 0.60),
                footer: Color::srgb(0.95, 0.85, 0.45),
                scroll_track: Color::srgb(0.14, 0.15, 0.17),
                scroll_thumb: Color::srgb(0.45, 0.47, 0.52),
                item_fill_alpha: 1.0,
                item_border_width: 0.0,
                tooltip_border_from_title: false,
            },
            hud: UiHudLook {
                panel_tint: None,
                panel_min_alpha: 0.0,
                panel_border: Color::NONE,
                panel_border_width: 0.0,
                panel_radius: 0.0,
                box_background: Color::srgba(0.05, 0.05, 0.08, 0.7),
                bar_border: Color::NONE,
                bar_border_width: 0.0,
                bar_radius: 0.0,
                bar_shine: None,
                bar_text: Color::WHITE,
                map_border: Color::NONE,
                map_border_width: 0.0,
                box_outline: Color::NONE,
                box_outline_width: 0.0,
                badge_fill: Color::srgba(0.05, 0.05, 0.08, 0.85),
                badge_border: Color::srgb(0.6, 0.6, 0.65),
                badge_border_width: 2.0,
                badge_text_share: 0.42,
            },
            loading: UiLoadingLook {
                fill: Color::srgb(0.05, 0.05, 0.07),
                text: Color::WHITE,
                text_size: 28.0,
            },
            art: UiArt::default(),
        }
    }
}

impl UiTheme {
    /// The font paths this theme loads (title first), without repeats.
    pub fn font_paths(&self) -> Vec<&'static str> {
        let mut paths: Vec<&'static str> = Vec::new();
        for path in [self.title_font, self.body_font].into_iter().flatten() {
            if !paths.contains(&path) {
                paths.push(path);
            }
        }
        paths
    }

    /// Problems that would draw a broken UI (a font that is not a `.ttf`/`.otf` path, a weight
    /// out of range, a size that is not positive), each naming the field. Empty when valid.
    pub fn problems(&self) -> Vec<String> {
        let mut problems = Vec::new();
        for (field, path) in [
            ("title_font", self.title_font),
            ("body_font", self.body_font),
        ] {
            if let Some(path) = path {
                let lower = path.to_ascii_lowercase();
                if !(lower.ends_with(".ttf") || lower.ends_with(".otf")) || path.contains("..") {
                    problems.push(format!(
                        "UiTheme::{field} `{path}` must be a .ttf or .otf path inside the assets \
                         folder (e.g. `fonts/Body.ttf`)"
                    ));
                }
            }
        }
        if !(100.0..=900.0).contains(&self.title_weight) {
            problems.push(format!(
                "UiTheme::title_weight must be 100 to 900, got {}",
                self.title_weight
            ));
        }
        for (field, size) in [
            ("title_size", self.title_size),
            ("corner_title_size", self.corner_title_size),
            ("button.text_size", self.button.text_size),
            ("loading.text_size", self.loading.text_size),
        ] {
            if !(size.is_finite() && size > 0.0) {
                problems.push(format!("UiTheme::{field} must be more than 0, got {size}"));
            }
        }
        if !(self.hud.badge_text_share > 0.0 && self.hud.badge_text_share <= 1.0) {
            problems.push(format!(
                "UiTheme::hud.badge_text_share must be more than 0 and at most 1, got {}",
                self.hud.badge_text_share
            ));
        }
        if !(0.0..=1.0).contains(&self.grid.item_fill_alpha) {
            problems.push(format!(
                "UiTheme::grid.item_fill_alpha must be 0 to 1, got {}",
                self.grid.item_fill_alpha
            ));
        }
        problems.extend(self.art.problems());
        problems
    }
}

/// The color a HUD panel is drawn in: the module's `panel` color, or with a theme tint the tint's
/// hue at the module's opacity, at least `panel_min_alpha` (a module keeps choosing how
/// see-through its panel is; the theme gives every panel one family of color and keeps it
/// readable). Pure.
pub fn hud_panel_fill(panel: Color, hud: &UiHudLook) -> Color {
    match hud.panel_tint {
        Some(tint) => tint.with_alpha(panel.alpha().max(hud.panel_min_alpha)),
        None => panel,
    }
}

/// The fill and border of an item's cells from its own color (`alpha` fades a dragged item): the
/// fill keeps `item_fill_alpha` of the color, the border (when `item_border_width` > 0) is the
/// color itself. Pure.
pub fn item_tile_colors(item_color: Color, grid: &UiGridLook, alpha: f32) -> (Color, Color) {
    let opacity = item_color.alpha() * alpha;
    let fill = item_color.with_alpha(opacity * grid.item_fill_alpha);
    let border = if grid.item_border_width > 0.0 {
        item_color.with_alpha(opacity)
    } else {
        Color::NONE
    };
    (fill, border)
}

/// The tooltip's border color: the first line's color when the theme says so (an item's name in
/// its rarity color) and there is a line, else the tooltip frame's border. Pure.
pub fn tooltip_border(first_line: Option<Color>, theme: &UiTheme) -> Color {
    match first_line {
        Some(color) if theme.grid.tooltip_border_from_title => color,
        _ => theme.tooltip.border,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_default_theme_is_valid_and_loads_no_font() {
        let theme = UiTheme::default();
        assert!(theme.problems().is_empty(), "{:?}", theme.problems());
        assert!(theme.font_paths().is_empty());
    }

    #[test]
    fn font_paths_lists_each_font_once_title_first() {
        let theme = UiTheme {
            title_font: Some("fonts/Title.ttf"),
            body_font: Some("fonts/Body.otf"),
            ..default()
        };
        assert_eq!(
            theme.font_paths(),
            vec!["fonts/Title.ttf", "fonts/Body.otf"]
        );
        let same = UiTheme {
            title_font: Some("fonts/One.ttf"),
            body_font: Some("fonts/One.ttf"),
            ..default()
        };
        assert_eq!(same.font_paths(), vec!["fonts/One.ttf"]);
    }

    #[test]
    fn problems_name_the_bad_field() {
        let theme = UiTheme {
            body_font: Some("fonts/Body.png"),
            title_font: Some("../outside.ttf"),
            title_weight: 1000.0,
            title_size: 0.0,
            ..default()
        };
        let problems = theme.problems().join("\n");
        assert!(
            problems.contains("UiTheme::body_font `fonts/Body.png`"),
            "{problems}"
        );
        assert!(
            problems.contains("UiTheme::title_font `../outside.ttf`"),
            "{problems}"
        );
        assert!(problems.contains("title_weight"), "{problems}");
        assert!(problems.contains("title_size"), "{problems}");
    }

    #[test]
    fn a_hud_tint_keeps_the_modules_opacity() {
        let module_panel = Color::srgba(0.0, 0.0, 0.0, 0.45);
        let mut hud = UiTheme::default().hud;
        assert_eq!(hud_panel_fill(module_panel, &hud), module_panel);
        hud.panel_tint = Some(Color::srgb(0.2, 0.1, 0.05));
        assert_eq!(
            hud_panel_fill(module_panel, &hud),
            Color::srgba(0.2, 0.1, 0.05, 0.45)
        );
        // A faint panel is raised to the theme's least opacity; a denser one keeps its own.
        hud.panel_min_alpha = 0.8;
        assert_eq!(
            hud_panel_fill(module_panel, &hud),
            Color::srgba(0.2, 0.1, 0.05, 0.8)
        );
        assert_eq!(
            hud_panel_fill(Color::srgba(0.0, 0.0, 0.0, 0.9), &hud),
            Color::srgba(0.2, 0.1, 0.05, 0.9)
        );
    }

    #[test]
    fn item_tiles_fill_with_their_color_unless_the_theme_borders_them() {
        let rare = Color::srgb(0.2, 0.4, 1.0);
        let mut grid = UiTheme::default().grid;
        assert_eq!(item_tile_colors(rare, &grid, 1.0), (rare, Color::NONE));
        grid.item_fill_alpha = 0.25;
        grid.item_border_width = 2.0;
        let (fill, border) = item_tile_colors(rare, &grid, 0.5);
        assert!((fill.alpha() - 0.125).abs() < 1e-6);
        assert!((border.alpha() - 0.5).abs() < 1e-6);
        assert_eq!(border.with_alpha(1.0), rare);
    }

    #[test]
    fn the_tooltip_border_follows_the_title_only_when_asked() {
        let legendary = Color::srgb(1.0, 0.6, 0.2);
        let mut theme = UiTheme::default();
        assert_eq!(
            tooltip_border(Some(legendary), &theme),
            theme.tooltip.border
        );
        theme.grid.tooltip_border_from_title = true;
        assert_eq!(tooltip_border(Some(legendary), &theme), legendary);
        assert_eq!(tooltip_border(None, &theme), theme.tooltip.border);
    }
}
