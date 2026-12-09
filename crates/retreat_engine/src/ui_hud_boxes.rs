//! Bars and maps of the HUD (crawler phase 4): how they are drawn and their commands. The rules of
//! what they show are the contract's (`retreat_engine_api/src/ui_hud.rs`, `HudKind::Bar`,
//! `HudKind::Map`); `ui_hud.rs` places them like every widget.
//!
//! Commands: `ui.set_fill <widget> <fill>`, `ui.map_rect <widget> <x0> <y0> <x1> <y1> <r> <g> <b>`,
//! `ui.map_marker <widget> <x> <y> <size> <r> <g> <b>`, `ui.clear_map <widget>`,
//! `assert.ui_bar <widget> <fill>`, `assert.ui_map_markers <widget> <count>`,
//! `assert.ui_map_marker <widget> <index> <x> <y>`.

use bevy::prelude::*;
use retreat_engine_api::{
    AppCommandExt, CommandArgs, CommandError, CommandOutcome, CommandResult, HUD_STACK_GAP,
    HUD_STACK_INSET, HudMap, HudMapMarker, HudMapRect, HudState, PanelRect, UiHud, UiTheme,
};

use crate::ui_theme::{
    FontRole, UiThemeAssets, insert_outline, insert_text_shadow, theme_font, with_border,
};
/// How near (map units) `assert.ui_map_marker` accepts a marker.
const MAP_MARKER_TOLERANCE: f32 = 0.02;

/// Registers the bar and map commands.
pub(crate) fn register_box_commands(app: &mut App) {
    app.register_command(
        "ui.set_fill",
        "ui.set_fill <widget> <fill 0..1>",
        set_fill_command,
    )
    .register_command(
        "ui.map_rect",
        "ui.map_rect <widget> <x0> <y0> <x1> <y1> <r> <g> <b>",
        map_rect_command,
    )
    .register_command(
        "ui.map_marker",
        "ui.map_marker <widget> <x> <y> <size> <r> <g> <b>",
        map_marker_command,
    )
    .register_command("ui.clear_map", "ui.clear_map <widget>", clear_map_command)
    .register_command(
        "assert.ui_bar",
        "assert.ui_bar <widget> <fill 0..1>",
        assert_bar_command,
    )
    .register_command(
        "assert.ui_map_markers",
        "assert.ui_map_markers <widget> <count>",
        assert_map_markers_command,
    )
    .register_command(
        "assert.ui_map_marker",
        "assert.ui_map_marker <widget> <index> <x> <y>",
        assert_map_marker_command,
    );
}

fn absolute(rect: PanelRect) -> Node {
    Node {
        position_type: PositionType::Absolute,
        left: px(rect.left),
        top: px(rect.top),
        width: px(rect.width),
        height: px(rect.height),
        ..default()
    }
}

/// A bar: its background (inside the theme's border), the filled part from the left with an
/// optional shine over its top half, the text centered on top.
pub(crate) fn spawn_bar(
    parent: &mut ChildSpawnerCommands,
    name: Name,
    state: &HudState,
    size: Vec2,
    theme: &UiTheme,
    fonts: &UiThemeAssets,
    in_stack: bool,
) {
    let (width, height) = (size.x, size.y);
    let look = &theme.hud;
    // A bar in a stack has no border, edge or round corners: the stack's frame is its border.
    let (border, radius) = if in_stack {
        (0.0, 0.0)
    } else {
        (look.bar_border_width, look.bar_radius)
    };
    // Children are placed inside the border.
    let inner = Vec2::new(width - 2.0 * border, height - 2.0 * border).max(Vec2::ZERO);
    let inner_radius = (radius - border).max(0.0);
    let mut frame = parent.spawn((
        name,
        with_border(
            Node {
                width: px(width),
                height: px(height),
                flex_shrink: 0.0,
                justify_content: JustifyContent::Center,
                align_items: AlignItems::Center,
                ..default()
            },
            border,
            radius,
        ),
        BackgroundColor(state.style.panel.unwrap_or(look.box_background)),
        Pickable::IGNORE,
    ));
    if border > 0.0 {
        frame.insert(BorderColor::all(look.bar_border));
    }
    if !in_stack {
        insert_outline(&mut frame, look.box_outline, look.box_outline_width);
    }
    frame.with_children(|bar| {
        let filled = inner.x * state.fill;
        let mut fill = bar.spawn((
            with_border(
                absolute(PanelRect {
                    left: 0.0,
                    top: 0.0,
                    width: filled,
                    height: inner.y,
                }),
                0.0,
                inner_radius,
            ),
            BackgroundColor(state.style.color),
            Pickable::IGNORE,
        ));
        // The art shades the fill in the bar's own color.
        if let Some(image) = fonts.art(theme.art.bar_fill) {
            fill.insert(image.with_color(state.style.color));
        }
        if let (Some(shine), true) = (look.bar_shine, filled > 0.0) {
            bar.spawn((
                with_border(
                    absolute(PanelRect {
                        left: 0.0,
                        top: 0.0,
                        width: filled,
                        height: (inner.y / 2.0).floor(),
                    }),
                    0.0,
                    inner_radius,
                ),
                BackgroundColor(shine),
                Pickable::IGNORE,
            ));
        }
        if !state.text.is_empty() {
            let mut text = bar.spawn((
                Text::new(state.text.clone()),
                theme_font(
                    theme,
                    fonts,
                    FontRole::Body,
                    (height * 0.8).clamp(8.0, 18.0),
                ),
                TextColor(look.bar_text),
                TextLayout::no_wrap(),
                Pickable::IGNORE,
            ));
            insert_text_shadow(&mut text, theme);
        }
    });
}

/// The frame of a stack of bars (`HudBlock::stack`), `size` its outer size: the theme's bar
/// border inside the layout's inset over the box background; the bars go in it with the
/// contract's gap. Returns the frame for the bars.
pub(crate) fn stack_frame(size: Vec2, theme: &UiTheme) -> impl Bundle {
    let look = &theme.hud;
    let border = look.bar_border_width.min(HUD_STACK_INSET);
    (
        with_border(
            Node {
                width: px(size.x),
                height: px(size.y),
                flex_shrink: 0.0,
                flex_direction: FlexDirection::Column,
                row_gap: px(HUD_STACK_GAP),
                padding: UiRect::all(px(HUD_STACK_INSET - border)),
                ..default()
            },
            border,
            look.bar_radius,
        ),
        BackgroundColor(look.box_background),
        BorderColor::all(if border > 0.0 {
            look.bar_border
        } else {
            Color::NONE
        }),
        Pickable::IGNORE,
    )
}

/// A badge: a diamond (a square turned 45 degrees, its corners on the box's edges) in the theme's
/// badge colors, the widget's text centered on it in the title font and the widget's color.
pub(crate) fn spawn_badge(
    parent: &mut ChildSpawnerCommands,
    name: Name,
    state: &HudState,
    size: f32,
    theme: &UiTheme,
    fonts: &UiThemeAssets,
) {
    let look = &theme.hud;
    let side = size / std::f32::consts::SQRT_2;
    parent
        .spawn((
            name,
            Node {
                width: px(size),
                height: px(size),
                flex_shrink: 0.0,
                justify_content: JustifyContent::Center,
                align_items: AlignItems::Center,
                ..default()
            },
            Pickable::IGNORE,
        ))
        .with_children(|badge| {
            let offset = (size - side) / 2.0;
            let mut diamond = badge.spawn((
                with_border(
                    absolute(PanelRect {
                        left: offset,
                        top: offset,
                        width: side,
                        height: side,
                    }),
                    look.badge_border_width,
                    0.0,
                ),
                BackgroundColor(look.badge_fill),
                BorderColor::all(look.badge_border),
                UiTransform::from_rotation(Rot2::degrees(45.0)),
                Pickable::IGNORE,
            ));
            insert_outline(&mut diamond, look.box_outline, look.box_outline_width);
            fonts.insert_art(&mut diamond, theme.art.badge);
            if !state.text.is_empty() {
                let mut text = badge.spawn((
                    Text::new(state.text.clone()),
                    theme_font(theme, fonts, FontRole::Title, size * look.badge_text_share),
                    TextColor(state.style.color),
                    TextLayout::no_wrap(),
                    Pickable::IGNORE,
                ));
                insert_text_shadow(&mut text, theme);
            }
        });
}

/// A map: its background, the rectangles, the markers (see the contract's module docs), then the
/// theme's map art over them all (a frame with a transparent middle).
pub(crate) fn spawn_map(
    parent: &mut ChildSpawnerCommands,
    name: Name,
    state: &HudState,
    outer_size: f32,
    theme: &UiTheme,
    assets: &UiThemeAssets,
) {
    let look = &theme.hud;
    let border = look.map_border_width;
    // Rectangles and markers are placed inside the border.
    let size = (outer_size - 2.0 * border).max(0.0);
    let inside = |at: Vec2| (0.0..=1.0).contains(&at.x) && (0.0..=1.0).contains(&at.y);
    let mut frame = parent.spawn((
        name,
        with_border(
            Node {
                width: px(outer_size),
                height: px(outer_size),
                flex_shrink: 0.0,
                overflow: Overflow::clip(),
                ..default()
            },
            border,
            0.0,
        ),
        BackgroundColor(state.style.panel.unwrap_or(look.box_background)),
        Pickable::IGNORE,
    ));
    if border > 0.0 {
        frame.insert(BorderColor::all(look.map_border));
    }
    insert_outline(&mut frame, look.box_outline, look.box_outline_width);
    frame.with_children(|map| {
        for wall in &state.map.rects {
            let min = wall.min.min(wall.max).clamp(Vec2::ZERO, Vec2::ONE);
            let max = wall.min.max(wall.max).clamp(Vec2::ZERO, Vec2::ONE);
            map.spawn((
                absolute(PanelRect {
                    left: min.x * size,
                    top: min.y * size,
                    width: ((max.x - min.x) * size).max(1.0),
                    height: ((max.y - min.y) * size).max(1.0),
                }),
                BackgroundColor(wall.color),
                Pickable::IGNORE,
            ));
        }
        for marker in state.map.markers.iter().filter(|marker| inside(marker.at)) {
            let half = marker.size / 2.0;
            map.spawn((
                absolute(PanelRect {
                    left: marker.at.x * size - half,
                    top: marker.at.y * size - half,
                    width: marker.size,
                    height: marker.size,
                }),
                BackgroundColor(marker.color),
                Pickable::IGNORE,
            ));
        }
        if let Some(image) = assets.art(theme.art.map) {
            map.spawn((
                absolute(PanelRect {
                    left: 0.0,
                    top: 0.0,
                    width: size,
                    height: size,
                }),
                image,
                Pickable::IGNORE,
            ));
        }
    });
}

/// Reads argument `index` as a finite number, naming `what` in the error.
fn number(args: &CommandArgs, index: usize, what: &str) -> Result<f32, CommandError> {
    let value: f32 = args.parse(index, what)?;
    if value.is_finite() {
        Ok(value)
    } else {
        Err(args.failure(format!("{what} must be a finite number, got {value}")))
    }
}

/// Reads an sRGB color (three numbers from 0 to 1) starting at argument `first`.
fn color_at(args: &CommandArgs, first: usize) -> Result<Color, CommandError> {
    let mut parts = [0.0f32; 3];
    for (offset, part) in parts.iter_mut().enumerate() {
        let value = number(args, first + offset, "color")?;
        if !(0.0..=1.0).contains(&value) {
            return Err(args.failure(format!("color numbers go from 0 to 1, got {value}")));
        }
        *part = value;
    }
    Ok(Color::srgb(parts[0], parts[1], parts[2]))
}

fn widget_state(world: &World, args: &CommandArgs) -> Result<HudState, CommandError> {
    let id: String = args.parse(0, "widget")?;
    world
        .resource::<UiHud>()
        .widget(&id)
        .cloned()
        .ok_or_else(|| args.failure(format!("there is no HUD widget `{id}`")))
}

/// Changes a map widget's contents.
fn change_map(
    world: &mut World,
    args: &CommandArgs,
    change: impl FnOnce(&mut HudMap),
) -> CommandResult {
    let state = widget_state(world, args)?;
    let mut map = state.map.clone();
    change(&mut map);
    world
        .resource_mut::<UiHud>()
        .set_map(state.widget.id, map)
        .map_err(|message| args.failure(message))?;
    Ok(CommandOutcome::Continue)
}

fn set_fill_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let id: String = args.parse(0, "widget")?;
    let fill = number(args, 1, "fill")?;
    world
        .resource_mut::<UiHud>()
        .set_fill(&id, fill)
        .map_err(|message| args.failure(message))?;
    Ok(CommandOutcome::Continue)
}

fn map_rect_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(8)?;
    let min = Vec2::new(number(args, 1, "x0")?, number(args, 2, "y0")?);
    let max = Vec2::new(number(args, 3, "x1")?, number(args, 4, "y1")?);
    let color = color_at(args, 5)?;
    change_map(world, args, |map| {
        map.rects.push(HudMapRect { min, max, color })
    })
}

fn map_marker_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(7)?;
    let at = Vec2::new(number(args, 1, "x")?, number(args, 2, "y")?);
    let size = number(args, 3, "size")?;
    let color = color_at(args, 4)?;
    change_map(world, args, |map| {
        map.markers.push(HudMapMarker { at, size, color })
    })
}

fn clear_map_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    change_map(world, args, |map| *map = HudMap::default())
}

/// The bar is shown and filled to within 0.01.
fn assert_bar_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let expected = number(args, 1, "fill")?;
    let state = widget_state(world, args)?;
    if state.visible && (state.fill - expected).abs() <= 0.01 {
        return Ok(CommandOutcome::Continue);
    }
    Err(args.failure(format!(
        "bar `{}` is {} with fill {:.3} (text `{}`), expected it shown with {expected:.3}",
        state.widget.id,
        if state.visible { "shown" } else { "hidden" },
        state.fill,
        state.text
    )))
}

/// The map is shown with exactly this many markers.
fn assert_map_markers_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let expected: usize = args.parse(1, "count")?;
    let state = widget_state(world, args)?;
    let count = state.map.markers.len();
    if state.visible && count == expected {
        return Ok(CommandOutcome::Continue);
    }
    Err(args.failure(format!(
        "map `{}` is {} with {count} markers, expected it shown with {expected}",
        state.widget.id,
        if state.visible { "shown" } else { "hidden" },
    )))
}

/// Marker `index` (from 0) is at (x, y), within [`MAP_MARKER_TOLERANCE`].
fn assert_map_marker_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(4)?;
    let index: usize = args.parse(1, "index")?;
    let expected = Vec2::new(number(args, 2, "x")?, number(args, 3, "y")?);
    let state = widget_state(world, args)?;
    let Some(marker) = state.map.markers.get(index) else {
        return Err(args.failure(format!(
            "map `{}` has {} markers, there is no marker {index}",
            state.widget.id,
            state.map.markers.len()
        )));
    };
    if marker.at.distance(expected) <= MAP_MARKER_TOLERANCE {
        return Ok(CommandOutcome::Continue);
    }
    Err(args.failure(format!(
        "marker {index} of map `{}` is at ({:.3}, {:.3}), expected ({:.3}, {:.3})",
        state.widget.id, marker.at.x, marker.at.y, expected.x, expected.y
    )))
}
