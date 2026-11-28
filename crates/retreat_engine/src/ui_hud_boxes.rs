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
    AppCommandExt, CommandArgs, CommandError, CommandOutcome, CommandResult, HudMap, HudMapMarker,
    HudMapRect, HudState, PanelRect, UiHud,
};

/// Behind a bar or map whose style has no panel color.
const DEFAULT_BOX_BACKGROUND: Color = Color::srgba(0.05, 0.05, 0.08, 0.7);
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

/// A bar: its background, the filled part from the left, the text centered on top.
pub(crate) fn spawn_bar(
    parent: &mut ChildSpawnerCommands,
    name: Name,
    state: &HudState,
    width: f32,
    height: f32,
) {
    parent
        .spawn((
            name,
            Node {
                width: px(width),
                height: px(height),
                flex_shrink: 0.0,
                justify_content: JustifyContent::Center,
                align_items: AlignItems::Center,
                ..default()
            },
            BackgroundColor(state.style.panel.unwrap_or(DEFAULT_BOX_BACKGROUND)),
            Pickable::IGNORE,
        ))
        .with_children(|bar| {
            bar.spawn((
                absolute(PanelRect {
                    left: 0.0,
                    top: 0.0,
                    width: width * state.fill,
                    height,
                }),
                BackgroundColor(state.style.color),
                Pickable::IGNORE,
            ));
            if !state.text.is_empty() {
                bar.spawn((
                    Text::new(state.text.clone()),
                    TextFont::from_font_size((height * 0.8).clamp(8.0, 18.0)),
                    TextColor(Color::WHITE),
                    TextLayout::no_wrap(),
                    Pickable::IGNORE,
                ));
            }
        });
}

/// A map: its background, the rectangles, then the markers (see the contract's module docs).
pub(crate) fn spawn_map(
    parent: &mut ChildSpawnerCommands,
    name: Name,
    state: &HudState,
    size: f32,
) {
    let inside = |at: Vec2| (0.0..=1.0).contains(&at.x) && (0.0..=1.0).contains(&at.y);
    parent
        .spawn((
            name,
            Node {
                width: px(size),
                height: px(size),
                flex_shrink: 0.0,
                overflow: Overflow::clip(),
                ..default()
            },
            BackgroundColor(state.style.panel.unwrap_or(DEFAULT_BOX_BACKGROUND)),
            Pickable::IGNORE,
        ))
        .with_children(|map| {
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
