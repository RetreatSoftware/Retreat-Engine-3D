//! On-screen readouts a module changes while the game runs: lines of text, a crosshair, bars (a
//! health bar, a cooldown) and maps (a minimap with markers). The engine draws them
//! (`retreat_engine/src/ui_hud.rs`).
//!
//! A module declares each widget with [`AppHudExt::register_hud_widget`] (an id, a place, a kind)
//! and then only changes the [`UiHud`] resource: [`UiHud::set_text`], [`UiHud::set_visible`],
//! [`UiHud::set_fill`] (a bar), [`UiHud::set_map`] (a map). Set them in an `Update` system from game
//! state (a rewind's replayed ticks never show).
//!
//! **Bars** ([`HudKind::Bar`], crawler phase 4): a box `width` x `height` pixels, filled from the
//! left to its fill (0 to 1) in the style's color over the style's panel color (dark when none),
//! with the widget's text centered on it. **Maps** ([`HudKind::Map`]): a square `size` pixels wide
//! over the panel color, holding [`HudMap`] rectangles (walls) and markers (dots), both in map
//! coordinates from 0 to 1 (x to the right, y downwards). Bars and maps stack at their anchor like
//! text lines (each is its own block) and are drawn even without text.
//!
//! **Stacks and badges (2026-12-09, Dungeon-Crawler's compact vitals):** bars that name the same
//! `stack` at one anchor are one block: [`HUD_STACK_GAP`] apart inside one frame
//! ([`HUD_STACK_INSET`] around them), in id order away from the anchor's edge (at the bottom the
//! first id is lowest, as single lines are). A [`HudKind::Badge`] (a diamond emblem with its short
//! text, a level) sits [`HUD_BADGE_GAP`] to the left of its stack, centered on it; the two are
//! placed at the anchor together. A badge whose stack shows no bar is not drawn; one badge per stack.
//!
//! **Layout is computed from what is shown** ([`compute_hud_layout`], pure): widgets at one anchor
//! stack in id order, hidden ones and text widgets with no text leave no gap, button panels at a top
//! corner push the text below them, a crosshair sits at the exact center and centered text goes below
//! it.
//!
//! **Looks** ([`HudStyle`], changed with [`UiHud::set_style`]): a color for the text or crosshair, and
//! optionally a background panel behind text. A panel is as wide as its longest line (plus padding).
//! Widgets next to each other at one anchor with the same panel color share one panel, so a table such
//! as a scoreboard is one box; give two neighbors different panel colors to keep them apart.
//!
//! Commands: `ui.set_text <widget> <text...>`, `ui.show_widget|hide_widget <widget>`,
//! `ui.set_text_color <widget> <r> <g> <b>`, `ui.set_panel <widget> <r> <g> <b> <a>`,
//! `ui.clear_panel <widget>` (sRGB numbers 0 to 1), `assert.ui_text <widget> <text...>`,
//! `assert.ui_text_color <widget> <r> <g> <b>`, `assert.ui_panel <widget> <r> <g> <b> <a>`.

use std::collections::BTreeMap;

use bevy::prelude::*;

use crate::{PANEL_GAP, PANEL_MARGIN, PanelRect};

/// Width of a text widget's box (narrower in a narrow view). Text is aligned to its anchor side.
pub const HUD_TEXT_WIDTH: f32 = 420.0;
/// A text box is this many times its font size high.
pub const HUD_LINE_HEIGHT: f32 = 1.3;
/// Space between a panel's edge and its text: left and right, and top and bottom.
pub const HUD_PANEL_PADDING: Vec2 = Vec2::new(10.0, 4.0);
/// Space between two bars of one stack.
pub const HUD_STACK_GAP: f32 = 3.0;
/// Space between a stack's frame and its bars (the frame's border is drawn inside it).
pub const HUD_STACK_INSET: f32 = 3.0;
/// Space between a badge and its stack.
pub const HUD_BADGE_GAP: f32 = 4.0;

/// Where a widget sits in the view.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HudAnchor {
    TopLeft,
    TopCenter,
    TopRight,
    Center,
    BottomLeft,
    BottomCenter,
    BottomRight,
}

/// What a widget is.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum HudKind {
    /// One line of text, empty until [`UiHud::set_text`].
    Text { font_size: f32 },
    /// A cross `size` pixels wide at the center of the view (its anchor is ignored).
    Crosshair { size: f32 },
    /// A bar `width` x `height` pixels, filled to [`UiHud::set_fill`] (see the module docs); bars
    /// naming one `stack` are drawn together in one frame (`None`: a bar of its own).
    Bar {
        width: f32,
        height: f32,
        stack: Option<&'static str>,
    },
    /// A diamond emblem `size` pixels wide and high with the widget's text in it, left of the bars
    /// of `stack` (see the module docs).
    Badge { size: f32, stack: &'static str },
    /// A square map `size` pixels wide showing [`UiHud::set_map`] (see the module docs).
    Map { size: f32 },
}

impl HudKind {
    /// The box a bar, map or badge takes (`None` for text and the crosshair).
    pub fn box_size(&self) -> Option<Vec2> {
        match *self {
            HudKind::Bar { width, height, .. } => Some(Vec2::new(width, height)),
            HudKind::Map { size } | HudKind::Badge { size, .. } => Some(Vec2::splat(size)),
            HudKind::Text { .. } | HudKind::Crosshair { .. } => None,
        }
    }
}

/// A filled rectangle of a map (a wall), corners from 0 to 1.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HudMapRect {
    pub min: Vec2,
    pub max: Vec2,
    pub color: Color,
}

/// A dot on a map: its middle (0 to 1), its width in pixels and color.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HudMapMarker {
    pub at: Vec2,
    pub size: f32,
    pub color: Color,
}

/// What a map widget shows (see the module docs). Rectangles are drawn first, then markers in order
/// (a later marker covers an earlier one). Points outside 0..1 are not drawn.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct HudMap {
    pub rects: Vec<HudMapRect>,
    pub markers: Vec<HudMapMarker>,
}

/// What a module declares for one widget.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HudWidget {
    /// Unique id, one word (`health`).
    pub id: &'static str,
    pub anchor: HudAnchor,
    pub kind: HudKind,
    /// Whether it is shown from the start.
    pub visible: bool,
}

/// How a widget looks; white without a panel unless a module changes it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HudStyle {
    /// Color of the text or the crosshair.
    pub color: Color,
    /// Background behind a text widget (usually translucent). A crosshair has none.
    pub panel: Option<Color>,
}

impl Default for HudStyle {
    fn default() -> Self {
        Self {
            color: Color::WHITE,
            panel: None,
        }
    }
}

/// A widget and what can change about it.
#[derive(Clone, Debug, PartialEq)]
pub struct HudState {
    pub widget: HudWidget,
    pub text: String,
    pub visible: bool,
    pub style: HudStyle,
    /// How full a bar is, 0 to 1.
    pub fill: f32,
    /// What a map shows.
    pub map: HudMap,
}

impl HudState {
    /// Whether it takes a place on screen: visible, and a text widget has text.
    pub fn is_drawn(&self) -> bool {
        self.visible && (!matches!(self.widget.kind, HudKind::Text { .. }) || !self.text.is_empty())
    }
}

/// Every widget of the app (a resource).
#[derive(Resource, Default, Debug)]
pub struct UiHud {
    widgets: BTreeMap<&'static str, HudState>,
}

impl UiHud {
    /// # Panics
    /// If the id is empty, has spaces or is registered twice, or a second badge names one stack.
    pub fn register(&mut self, widget: HudWidget) {
        assert!(
            !widget.id.is_empty() && !widget.id.contains(char::is_whitespace),
            "UiHud::register: invalid widget id `{}`; an id is one word like `health`",
            widget.id
        );
        if let HudKind::Badge { stack, .. } = widget.kind {
            let other = self.widgets.values().find(|state| {
                matches!(state.widget.kind, HudKind::Badge { stack: taken, .. } if taken == stack)
            });
            if let Some(other) = other {
                panic!(
                    "UiHud::register: badges `{}` and `{}` both name the stack `{stack}`; a stack \
                     has one badge",
                    other.widget.id, widget.id
                );
            }
        }
        let state = HudState {
            widget,
            text: String::new(),
            visible: widget.visible,
            style: HudStyle::default(),
            fill: 0.0,
            map: HudMap::default(),
        };
        assert!(
            self.widgets.insert(widget.id, state).is_none(),
            "UiHud::register: widget `{}` is registered twice; widget ids must be unique",
            widget.id
        );
    }

    /// Every widget, in id order.
    pub fn widgets(&self) -> impl Iterator<Item = &HudState> {
        self.widgets.values()
    }

    pub fn widget(&self, id: &str) -> Option<&HudState> {
        self.widgets.get(id)
    }

    /// Whether setting this text would change anything (so a system can avoid marking the
    /// resource changed every frame).
    pub fn has_text(&self, id: &str, text: &str) -> bool {
        self.widget(id).is_some_and(|state| state.text == text)
    }

    pub fn set_text(&mut self, id: &str, text: impl Into<String>) -> Result<(), String> {
        self.state_mut(id)?.text = text.into();
        Ok(())
    }

    pub fn set_visible(&mut self, id: &str, visible: bool) -> Result<(), String> {
        self.state_mut(id)?.visible = visible;
        Ok(())
    }

    /// Like [`UiHud::has_text`], for the looks.
    pub fn has_style(&self, id: &str, style: HudStyle) -> bool {
        self.widget(id).is_some_and(|state| state.style == style)
    }

    pub fn set_style(&mut self, id: &str, style: HudStyle) -> Result<(), String> {
        self.state_mut(id)?.style = style;
        Ok(())
    }

    /// Whether the bar's fill is already `fill` (see [`UiHud::has_text`]).
    pub fn has_fill(&self, id: &str, fill: f32) -> bool {
        self.widget(id)
            .is_some_and(|state| state.fill == fill.clamp(0.0, 1.0))
    }

    /// Sets how full a bar is (clamped to 0..1; a NaN counts as 0).
    pub fn set_fill(&mut self, id: &str, fill: f32) -> Result<(), String> {
        let state = self.state_mut(id)?;
        if !matches!(state.widget.kind, HudKind::Bar { .. }) {
            return Err(format!("HUD widget `{id}` is not a bar"));
        }
        state.fill = if fill.is_nan() {
            0.0
        } else {
            fill.clamp(0.0, 1.0)
        };
        Ok(())
    }

    /// Whether the map already shows `map`.
    pub fn has_map(&self, id: &str, map: &HudMap) -> bool {
        self.widget(id).is_some_and(|state| state.map == *map)
    }

    /// Sets what a map shows.
    pub fn set_map(&mut self, id: &str, map: HudMap) -> Result<(), String> {
        let state = self.state_mut(id)?;
        if !matches!(state.widget.kind, HudKind::Map { .. }) {
            return Err(format!("HUD widget `{id}` is not a map"));
        }
        state.map = map;
        Ok(())
    }

    fn state_mut(&mut self, id: &str) -> Result<&mut HudState, String> {
        let ids: Vec<&str> = self.widgets.keys().copied().collect();
        self.widgets
            .get_mut(id)
            .ok_or_else(|| format!("no HUD widget `{id}`; widgets: {}", ids.join(", ")))
    }
}

/// The height the shown button panels take at the top corners (stacked panels included), margin
/// excluded: where the HUD's top-corner text starts. Pure; the one rule the HUD and grid windows
/// share.
pub fn hud_occupied_by_panels(panels: &crate::UiPanels, viewport: Vec2) -> HudOccupied {
    let mut occupied = HudOccupied::default();
    for (id, layout) in panels.layouts(viewport) {
        let Some(panel) = panels.panel(id) else {
            continue;
        };
        let height = layout.bounds.top + layout.bounds.height - PANEL_MARGIN;
        if panel.anchor == crate::PanelAnchor::BottomLeft {
            // Measured up from the bottom edge, margin excluded.
            let taken = viewport.y - layout.bounds.top - PANEL_MARGIN;
            occupied.bottom_left = occupied.bottom_left.max(taken);
            continue;
        }
        match panel.anchor {
            crate::PanelAnchor::TopLeft => occupied.top_left = occupied.top_left.max(height),
            crate::PanelAnchor::TopRight => occupied.top_right = occupied.top_right.max(height),
            crate::PanelAnchor::Center | crate::PanelAnchor::BottomLeft => {}
        }
    }
    occupied
}

/// How far down the top of the view is taken by what is shown there: the button panels at the top
/// corners and the HUD text anchored at the top (left, center, right; laid out below the panels
/// exactly as the HUD draws it). Grid windows start below it, so they never cover a button or a
/// label. Computed from what is shown: a hidden panel or widget takes no room. Pure.
pub fn top_area_bottom(panels: &crate::UiPanels, hud: &[&HudState], viewport: Vec2) -> f32 {
    let panels_bottom = panels
        .layouts(viewport)
        .iter()
        .filter(|(id, _)| {
            panels.panel(id).is_some_and(|panel| {
                !matches!(
                    panel.anchor,
                    crate::PanelAnchor::Center | crate::PanelAnchor::BottomLeft
                )
            })
        })
        .map(|(_, layout)| layout.bounds.top + layout.bounds.height)
        .fold(0.0, f32::max);
    let hud_bottom = compute_hud_layout(hud, viewport, hud_occupied_by_panels(panels, viewport))
        .iter()
        .filter(|block| {
            matches!(
                block.anchor,
                HudAnchor::TopLeft | HudAnchor::TopCenter | HudAnchor::TopRight
            )
        })
        .map(|block| block.rect.top + block.rect.height)
        .fold(0.0, f32::max);
    panels_bottom.max(hud_bottom)
}

/// How much of the bottom of the view HUD text anchored at the bottom takes (0 when none): the
/// item windows stay above it. Pure.
pub fn bottom_area_height(panels: &crate::UiPanels, hud: &[&HudState], viewport: Vec2) -> f32 {
    compute_hud_layout(hud, viewport, hud_occupied_by_panels(panels, viewport))
        .iter()
        .filter(|block| {
            matches!(
                block.anchor,
                HudAnchor::BottomLeft | HudAnchor::BottomCenter | HudAnchor::BottomRight
            )
        })
        .map(|block| viewport.y - block.rect.top)
        .fold(0.0, f32::max)
}

/// How much height the button panels take at the top corners, margin excluded.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct HudOccupied {
    pub top_left: f32,
    pub top_right: f32,
    /// Measured up from the bottom edge (bottom-left panels).
    pub bottom_left: f32,
}

/// Widgets drawn together: one crosshair, one text line, one bar or map, or the lines sharing a
/// panel.
#[derive(Clone, Debug, PartialEq)]
pub struct HudBlock {
    pub anchor: HudAnchor,
    /// The space the block takes. Text blocks are [`HUD_TEXT_WIDTH`] wide boxes; the panel drawn in
    /// one is only as wide as its text, on the anchor's side.
    pub rect: PanelRect,
    pub panel: Option<Color>,
    /// Each widget's line inside `rect`, from top to bottom.
    pub lines: Vec<(&'static str, PanelRect)>,
    /// Whether it is a stack of bars: one frame around `rect`, its lines the bars inside it.
    pub stack: bool,
}

/// Widgets that go into one block.
struct TextGroup {
    anchor: HudAnchor,
    panel: Option<Color>,
    /// (widget id, line height), in id order.
    lines: Vec<(&'static str, f32)>,
    /// The stack the group's bars name (`None`: text lines, or a bar or map of its own).
    stack: Option<&'static str>,
    /// A stack's widest bar.
    stack_width: f32,
    /// The stack's badge: (widget id, size).
    badge: Option<(&'static str, f32)>,
}

impl TextGroup {
    fn new(anchor: HudAnchor, panel: Option<Color>, line: (&'static str, f32)) -> Self {
        Self {
            anchor,
            panel,
            lines: vec![line],
            stack: None,
            stack_width: 0.0,
            badge: None,
        }
    }
}

/// Where every drawn widget ([`HudState::is_drawn`]) goes, in blocks. Pure: from the widgets (in id
/// order), the view size and the space button panels take.
pub fn compute_hud_layout(
    widgets: &[&HudState],
    viewport: Vec2,
    occupied: HudOccupied,
) -> Vec<HudBlock> {
    let width = HUD_TEXT_WIDTH.min((viewport.x - 2.0 * PANEL_MARGIN).max(0.0));
    let mut crosshair = 0.0f32;
    let mut blocks = Vec::new();
    let mut groups: Vec<TextGroup> = Vec::new();
    // (anchor, stack, widget id, size) of each drawn badge.
    let mut badges = Vec::new();
    for state in widgets.iter().filter(|state| state.is_drawn()) {
        let id = state.widget.id;
        match state.widget.kind {
            HudKind::Crosshair { size } => {
                crosshair = crosshair.max(size);
                let corner = (viewport - Vec2::splat(size)) / 2.0;
                let rect = PanelRect {
                    left: corner.x,
                    top: corner.y,
                    width: size,
                    height: size,
                };
                blocks.push(HudBlock {
                    anchor: HudAnchor::Center,
                    rect,
                    panel: None,
                    lines: vec![(id, rect)],
                    stack: false,
                });
            }
            HudKind::Bar {
                width: bar_width,
                height,
                stack: Some(stack),
            } => {
                let anchor = state.widget.anchor;
                let joined = groups
                    .iter_mut()
                    .find(|group| group.anchor == anchor && group.stack == Some(stack));
                match joined {
                    Some(group) => {
                        group.lines.push((id, height));
                        group.stack_width = group.stack_width.max(bar_width);
                    }
                    None => groups.push(TextGroup {
                        stack: Some(stack),
                        stack_width: bar_width,
                        ..TextGroup::new(anchor, None, (id, height))
                    }),
                }
            }
            HudKind::Badge { size, stack } => badges.push((state.widget.anchor, stack, id, size)),
            HudKind::Bar { stack: None, .. } | HudKind::Map { .. } => {
                // Its own block: nothing joins it (its panel color is its background).
                let size = state
                    .widget
                    .kind
                    .box_size()
                    .expect("a bar or map has a box");
                groups.push(TextGroup::new(state.widget.anchor, None, (id, size.y)));
            }
            HudKind::Text { font_size } => {
                let (anchor, panel) = (state.widget.anchor, state.style.panel);
                let line = (id, font_size * HUD_LINE_HEIGHT);
                let neighbor = groups.iter_mut().rev().find(|group| group.anchor == anchor);
                match neighbor {
                    Some(group)
                        if panel.is_some() && group.panel == panel && group.stack.is_none() =>
                    {
                        group.lines.push(line)
                    }
                    _ => groups.push(TextGroup::new(anchor, panel, line)),
                }
            }
        }
    }
    // Each badge joins its stack (one per stack: `UiHud::register`); without bars it is not drawn.
    for (anchor, stack, id, size) in badges {
        if let Some(group) = groups
            .iter_mut()
            .find(|group| group.anchor == anchor && group.stack == Some(stack))
        {
            group.badge = Some((id, size));
        }
    }
    // The next free y of each anchor: downwards from the top, upwards from the bottom.
    let below = |taken: f32| PANEL_MARGIN + if taken > 0.0 { taken + PANEL_GAP } else { 0.0 };
    let mut top_left = below(occupied.top_left);
    let mut top_center = PANEL_MARGIN;
    let mut top_right = below(occupied.top_right);
    let mut center = viewport.y / 2.0
        + if crosshair > 0.0 {
            crosshair / 2.0 + PANEL_GAP
        } else {
            0.0
        };
    let bottom_edge = viewport.y - PANEL_MARGIN;
    let mut bottom_left = bottom_edge
        - if occupied.bottom_left > 0.0 {
            occupied.bottom_left + PANEL_GAP
        } else {
            0.0
        };
    let mut bottom_center = bottom_edge;
    let mut bottom_right = bottom_edge;
    let left = PANEL_MARGIN;
    let middle = (viewport.x - width) / 2.0;
    let right = viewport.x - PANEL_MARGIN - width;
    for group in groups {
        let TextGroup {
            anchor,
            panel,
            mut lines,
            stack,
            stack_width,
            badge,
        } = group;
        let padding = if panel.is_some() {
            HUD_PANEL_PADDING.y
        } else {
            0.0
        };
        let heights = lines.iter().map(|(_, height)| height).sum::<f32>();
        // A stack: its frame (bars, gaps, inset) and its badge beside it.
        let frame = Vec2::new(
            stack_width + 2.0 * HUD_STACK_INSET,
            heights + HUD_STACK_GAP * (lines.len() as f32 - 1.0) + 2.0 * HUD_STACK_INSET,
        );
        let badge_size = badge.map_or(0.0, |(_, size)| size);
        let tall = if stack.is_some() {
            frame.y.max(badge_size)
        } else {
            heights + 2.0 * padding
        };
        let down = |cursor: &mut f32| {
            let top = *cursor;
            *cursor += tall + PANEL_GAP;
            top
        };
        let up = |cursor: &mut f32| {
            *cursor -= tall;
            let top = *cursor;
            *cursor -= PANEL_GAP;
            top
        };
        let (x, y) = match anchor {
            HudAnchor::TopLeft => (left, down(&mut top_left)),
            HudAnchor::TopCenter => (middle, down(&mut top_center)),
            HudAnchor::TopRight => (right, down(&mut top_right)),
            HudAnchor::Center => (middle, down(&mut center)),
            HudAnchor::BottomLeft => (left, up(&mut bottom_left)),
            HudAnchor::BottomCenter => (middle, up(&mut bottom_center)),
            HudAnchor::BottomRight => (right, up(&mut bottom_right)),
        };
        // At the bottom the first id sits lowest, as single lines do.
        if matches!(
            anchor,
            HudAnchor::BottomLeft | HudAnchor::BottomCenter | HudAnchor::BottomRight
        ) {
            lines.reverse();
        }
        if stack.is_some() {
            // Badge and frame side by side, placed at the anchor together.
            let badge_room = badge.map_or(0.0, |(_, size)| size + HUD_BADGE_GAP);
            let total = badge_room + frame.x;
            let x = match anchor {
                HudAnchor::TopLeft | HudAnchor::BottomLeft => PANEL_MARGIN,
                HudAnchor::TopCenter | HudAnchor::Center | HudAnchor::BottomCenter => {
                    (viewport.x - total) / 2.0
                }
                HudAnchor::TopRight | HudAnchor::BottomRight => viewport.x - PANEL_MARGIN - total,
            };
            if let Some((id, size)) = badge {
                let rect = PanelRect {
                    left: x,
                    top: y + (tall - size) / 2.0,
                    width: size,
                    height: size,
                };
                blocks.push(HudBlock {
                    anchor,
                    rect,
                    panel: None,
                    lines: vec![(id, rect)],
                    stack: false,
                });
            }
            let rect = PanelRect {
                left: x + badge_room,
                top: y + (tall - frame.y) / 2.0,
                width: frame.x,
                height: frame.y,
            };
            let mut line_top = rect.top + HUD_STACK_INSET;
            let lines = lines
                .into_iter()
                .map(|(id, height)| {
                    let line = PanelRect {
                        left: rect.left + HUD_STACK_INSET,
                        top: line_top,
                        width: stack_width,
                        height,
                    };
                    line_top += height + HUD_STACK_GAP;
                    (id, line)
                })
                .collect();
            blocks.push(HudBlock {
                anchor,
                rect,
                panel: None,
                lines,
                stack: true,
            });
            continue;
        }
        let mut line_top = y + padding;
        let lines = lines
            .into_iter()
            .map(|(id, height)| {
                let rect = PanelRect {
                    left: x,
                    top: line_top,
                    width,
                    height,
                };
                line_top += height;
                (id, rect)
            })
            .collect();
        let rect = PanelRect {
            left: x,
            top: y,
            width,
            height: tall,
        };
        blocks.push(HudBlock {
            anchor,
            rect,
            panel,
            lines,
            stack: false,
        });
    }
    blocks
}

/// Adds `register_hud_widget` to Bevy's `App`.
pub trait AppHudExt {
    fn register_hud_widget(&mut self, widget: HudWidget) -> &mut Self;
}

impl AppHudExt for App {
    fn register_hud_widget(&mut self, widget: HudWidget) -> &mut Self {
        self.init_resource::<UiHud>();
        self.world_mut().resource_mut::<UiHud>().register(widget);
        self
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const VIEW: Vec2 = Vec2::new(1280.0, 720.0);

    fn text(id: &'static str, anchor: HudAnchor) -> HudState {
        HudState {
            widget: HudWidget {
                id,
                anchor,
                kind: HudKind::Text { font_size: 20.0 },
                visible: true,
            },
            text: id.to_string(),
            visible: true,
            style: HudStyle::default(),
            fill: 0.0,
            map: HudMap::default(),
        }
    }

    fn boxed(id: &'static str, anchor: HudAnchor, kind: HudKind) -> HudState {
        let mut state = text(id, anchor);
        state.widget.kind = kind;
        state.text.clear();
        state
    }

    #[test]
    fn bars_and_maps_stack_like_lines_without_text_and_never_share_a_panel() {
        let bar = HudKind::Bar {
            width: 300.0,
            height: 14.0,
            stack: None,
        };
        let widgets = [
            boxed("a_health", HudAnchor::BottomCenter, bar),
            boxed("b_mana", HudAnchor::BottomCenter, bar),
            paneled("c_note", HudAnchor::BottomCenter, 0.0),
            boxed("map", HudAnchor::BottomRight, HudKind::Map { size: 180.0 }),
        ];
        let blocks = layout(&widgets, VIEW, HudOccupied::default());
        assert_eq!(
            blocks.len(),
            4,
            "every bar and the map are blocks of their own"
        );
        let (health, mana, note) = (
            rect(&blocks, "a_health"),
            rect(&blocks, "b_mana"),
            rect(&blocks, "c_note"),
        );
        assert_eq!(health.height, 14.0);
        assert_eq!(health.top + health.height, 720.0 - PANEL_MARGIN);
        assert_eq!(mana.top + mana.height, health.top - PANEL_GAP);
        assert!(note.top + note.height <= mana.top);
        let map = rect(&blocks, "map");
        assert_eq!(map.height, 180.0);
        assert_eq!(map.top + map.height, 720.0 - PANEL_MARGIN);
        // A hidden bar leaves no gap.
        let mut hidden = widgets.clone();
        hidden[0].visible = false;
        let blocks = layout(&hidden, VIEW, HudOccupied::default());
        assert_eq!(rect(&blocks, "b_mana").top, health.top);
    }

    fn stacked(width: f32, height: f32) -> HudKind {
        HudKind::Bar {
            width,
            height,
            stack: Some("vitals"),
        }
    }

    #[test]
    fn a_stack_is_one_framed_block_beside_its_badge_centered_at_the_anchor() {
        let badge = HudKind::Badge {
            size: 44.0,
            stack: "vitals",
        };
        let widgets = [
            boxed("v0_level", HudAnchor::BottomCenter, badge),
            boxed("v1_xp", HudAnchor::BottomCenter, stacked(240.0, 5.0)),
            boxed("v2_mana", HudAnchor::BottomCenter, stacked(240.0, 9.0)),
            boxed("v4_health", HudAnchor::BottomCenter, stacked(240.0, 16.0)),
            boxed(
                "v9_channel",
                HudAnchor::BottomCenter,
                HudKind::Bar {
                    width: 200.0,
                    height: 20.0,
                    stack: None,
                },
            ),
        ];
        let blocks = layout(&widgets, VIEW, HudOccupied::default());
        assert_eq!(blocks.len(), 3, "badge, the stack and the lone bar");
        let frame = blocks.iter().find(|block| block.stack).unwrap();
        let inner = 5.0 + 9.0 + 16.0 + 2.0 * HUD_STACK_GAP;
        assert_eq!(frame.rect.height, inner + 2.0 * HUD_STACK_INSET);
        assert_eq!(frame.rect.width, 240.0 + 2.0 * HUD_STACK_INSET);
        // In id order away from the bottom edge: experience lowest, health on top.
        let (xp, mana, health) = (
            rect(&blocks, "v1_xp"),
            rect(&blocks, "v2_mana"),
            rect(&blocks, "v4_health"),
        );
        assert_eq!(health.top, frame.rect.top + HUD_STACK_INSET);
        assert_eq!(mana.top, health.top + 16.0 + HUD_STACK_GAP);
        assert_eq!(xp.top, mana.top + 9.0 + HUD_STACK_GAP);
        assert_eq!(xp.left, frame.rect.left + HUD_STACK_INSET);
        // The badge is left of the frame, centered on it; the pair is centered in the view.
        let level = rect(&blocks, "v0_level");
        assert_eq!(level.left + level.width + HUD_BADGE_GAP, frame.rect.left);
        let middle = |rect: PanelRect| rect.top + rect.height / 2.0;
        assert_eq!(middle(level), middle(frame.rect));
        let total = level.width + HUD_BADGE_GAP + frame.rect.width;
        assert_eq!(level.left, (VIEW.x - total) / 2.0);
        // The block is as tall as its badge or frame, at the margin; the lone bar goes above it.
        let tall = frame.rect.height.max(44.0);
        assert_eq!(level.top + (44.0 + tall) / 2.0, VIEW.y - PANEL_MARGIN);
        let channel = rect(&blocks, "v9_channel");
        assert_eq!(
            channel.top + channel.height,
            VIEW.y - PANEL_MARGIN - tall - PANEL_GAP
        );
    }

    #[test]
    fn a_hidden_bar_leaves_no_gap_in_its_stack_and_a_badge_needs_a_bar() {
        let badge = HudKind::Badge {
            size: 30.0,
            stack: "vitals",
        };
        let mut widgets = [
            boxed("a_level", HudAnchor::TopLeft, badge),
            boxed("b_health", HudAnchor::TopLeft, stacked(200.0, 16.0)),
            boxed("c_mana", HudAnchor::TopLeft, stacked(200.0, 9.0)),
        ];
        widgets[1].visible = false;
        let blocks = layout(&widgets, VIEW, HudOccupied::default());
        let frame = blocks.iter().find(|block| block.stack).unwrap();
        assert_eq!(frame.lines.len(), 1);
        assert_eq!(frame.rect.height, 9.0 + 2.0 * HUD_STACK_INSET);
        // At the left anchor the badge starts at the margin, the frame after it.
        assert_eq!(rect(&blocks, "a_level").left, PANEL_MARGIN);
        widgets[2].visible = false;
        let blocks = layout(&widgets, VIEW, HudOccupied::default());
        assert!(blocks.is_empty(), "no bar of its stack shown: no badge");
    }

    #[test]
    #[should_panic(expected = "both name the stack `vitals`")]
    fn two_badges_cannot_name_one_stack() {
        let mut hud = UiHud::default();
        for id in ["one", "two"] {
            hud.register(HudWidget {
                id,
                anchor: HudAnchor::BottomCenter,
                kind: HudKind::Badge {
                    size: 30.0,
                    stack: "vitals",
                },
                visible: true,
            });
        }
    }

    #[test]
    fn fills_are_clamped_and_only_bars_take_them() {
        let mut hud = UiHud::default();
        hud.register(HudWidget {
            id: "bar",
            anchor: HudAnchor::BottomCenter,
            kind: HudKind::Bar {
                width: 100.0,
                height: 10.0,
                stack: None,
            },
            visible: true,
        });
        hud.register(HudWidget {
            id: "map",
            anchor: HudAnchor::BottomRight,
            kind: HudKind::Map { size: 100.0 },
            visible: true,
        });
        hud.set_fill("bar", 1.5).unwrap();
        assert!(hud.has_fill("bar", 1.0));
        hud.set_fill("bar", f32::NAN).unwrap();
        assert!(hud.has_fill("bar", 0.0));
        assert!(hud.set_fill("map", 0.5).unwrap_err().contains("not a bar"));
        let map = HudMap {
            rects: Vec::new(),
            markers: vec![HudMapMarker {
                at: Vec2::splat(0.5),
                size: 6.0,
                color: Color::WHITE,
            }],
        };
        hud.set_map("map", map.clone()).unwrap();
        assert!(hud.has_map("map", &map));
        assert!(hud.set_map("bar", map).unwrap_err().contains("not a map"));
        assert!(
            hud.widget("bar").unwrap().is_drawn(),
            "a bar is drawn without text"
        );
    }

    fn paneled(id: &'static str, anchor: HudAnchor, shade: f32) -> HudState {
        let mut state = text(id, anchor);
        state.style.panel = Some(Color::srgba(shade, shade, shade, 0.5));
        state
    }

    fn cross() -> HudState {
        let mut state = text("cross", HudAnchor::TopLeft);
        state.widget.kind = HudKind::Crosshair { size: 24.0 };
        state.text.clear();
        state
    }

    fn layout(widgets: &[HudState], viewport: Vec2, occupied: HudOccupied) -> Vec<HudBlock> {
        compute_hud_layout(&widgets.iter().collect::<Vec<_>>(), viewport, occupied)
    }

    fn rect(blocks: &[HudBlock], id: &str) -> PanelRect {
        blocks
            .iter()
            .flat_map(|block| &block.lines)
            .find(|(found, _)| *found == id)
            .unwrap()
            .1
    }

    #[test]
    fn the_crosshair_is_centered_and_center_text_goes_below_it() {
        let none = HudOccupied::default();
        let blocks = layout(&[cross(), text("note", HudAnchor::Center)], VIEW, none);
        let cross = rect(&blocks, "cross");
        assert_eq!((cross.left, cross.top), (628.0, 348.0));
        let note = rect(&blocks, "note");
        assert!(note.top >= cross.top + cross.height);
        assert_eq!(note.left + note.width / 2.0, 640.0);
        let alone = layout(&[text("note", HudAnchor::Center)], VIEW, none);
        assert_eq!(
            rect(&alone, "note").top,
            360.0,
            "no gap without a crosshair"
        );
    }

    #[test]
    fn widgets_stack_from_their_corner_and_panels_push_them_down() {
        let widgets = [
            text("a", HudAnchor::BottomLeft),
            text("b", HudAnchor::BottomLeft),
            text("c", HudAnchor::TopRight),
        ];
        let occupied = HudOccupied {
            top_left: 0.0,
            top_right: 36.0,
            bottom_left: 0.0,
        };
        let blocks = layout(&widgets, VIEW, occupied);
        let (a, b) = (rect(&blocks, "a"), rect(&blocks, "b"));
        assert_eq!(a.top + a.height, 720.0 - PANEL_MARGIN);
        assert_eq!(b.top + b.height, a.top - PANEL_GAP);
        let c = rect(&blocks, "c");
        assert_eq!(c.top, PANEL_MARGIN + 36.0 + PANEL_GAP);
        assert_eq!(c.left + c.width, 1280.0 - PANEL_MARGIN);
        // Without `a`, `b` takes its place.
        let blocks = layout(&widgets[1..], VIEW, occupied);
        assert_eq!(rect(&blocks, "b").top, a.top);
    }

    #[test]
    fn hidden_and_empty_widgets_take_no_space() {
        let mut empty = text("a", HudAnchor::TopLeft);
        empty.text.clear();
        let mut hidden = text("b", HudAnchor::TopLeft);
        hidden.visible = false;
        let blocks = layout(
            &[empty, hidden, text("c", HudAnchor::TopLeft)],
            VIEW,
            HudOccupied::default(),
        );
        assert_eq!(blocks.len(), 1);
        assert_eq!(rect(&blocks, "c").top, PANEL_MARGIN);
    }

    #[test]
    fn neighbors_with_the_same_panel_share_one_block_with_padding() {
        let widgets = [
            paneled("a", HudAnchor::TopLeft, 0.0),
            // Another anchor in between does not split the run.
            paneled("b", HudAnchor::TopRight, 0.0),
            paneled("c", HudAnchor::TopLeft, 0.0),
            paneled("d", HudAnchor::TopLeft, 0.5),
            text("e", HudAnchor::TopLeft),
            text("f", HudAnchor::TopLeft),
        ];
        let blocks = layout(&widgets, VIEW, HudOccupied::default());
        let ids: Vec<Vec<&str>> = blocks
            .iter()
            .map(|block| block.lines.iter().map(|line| line.0).collect())
            .collect();
        assert_eq!(
            ids,
            [vec!["a", "c"], vec!["b"], vec!["d"], vec!["e"], vec!["f"]]
        );
        let shared = &blocks[0];
        let (a, c) = (rect(&blocks, "a"), rect(&blocks, "c"));
        assert_eq!(a.top, shared.rect.top + HUD_PANEL_PADDING.y);
        assert_eq!(c.top, a.top + a.height, "no gap inside a panel");
        assert_eq!(
            shared.rect.height,
            a.height + c.height + 2.0 * HUD_PANEL_PADDING.y
        );
        assert_eq!(
            blocks[2].rect.top,
            shared.rect.top + shared.rect.height + PANEL_GAP
        );
        assert_eq!(blocks[3].rect.height, 20.0 * HUD_LINE_HEIGHT);
    }

    #[test]
    fn a_bottom_panel_keeps_the_first_id_lowest() {
        let widgets = [
            paneled("a", HudAnchor::BottomRight, 0.0),
            paneled("b", HudAnchor::BottomRight, 0.0),
        ];
        let blocks = layout(&widgets, VIEW, HudOccupied::default());
        assert_eq!(blocks.len(), 1);
        assert!(rect(&blocks, "b").top < rect(&blocks, "a").top);
        let bottom = blocks[0].rect.top + blocks[0].rect.height;
        assert_eq!(bottom, 720.0 - PANEL_MARGIN);
    }

    #[test]
    fn a_narrow_view_shrinks_text_boxes() {
        let blocks = layout(
            &[text("a", HudAnchor::TopCenter)],
            Vec2::new(300.0, 200.0),
            HudOccupied::default(),
        );
        assert_eq!(rect(&blocks, "a").width, 300.0 - 2.0 * PANEL_MARGIN);
    }

    #[test]
    fn grid_windows_start_below_every_shown_panel_and_top_label() {
        use crate::{PanelAnchor, PanelDirection, UiButtonEntry, UiPanel, UiPanels};
        const ENTRIES: &[UiButtonEntry] = &[UiButtonEntry {
            id: "a",
            label: "A",
            command_line: "x.a",
        }];
        let mut panels = UiPanels::default();
        panels.register(UiPanel {
            id: "tools",
            title: None,
            anchor: PanelAnchor::TopLeft,
            direction: PanelDirection::Column,
            entries: ENTRIES,
            visible: true,
        });
        let panel_bottom =
            panels.layouts(VIEW)[0].1.bounds.top + panels.layouts(VIEW)[0].1.bounds.height;
        // Only the panel: windows start below it.
        assert_eq!(top_area_bottom(&panels, &[], VIEW), panel_bottom);
        // A label under the panel at the same corner (the area name): windows start below it.
        let area = text("area", HudAnchor::TopLeft);
        let blocks = layout(
            std::slice::from_ref(&area),
            VIEW,
            hud_occupied_by_panels(&panels, VIEW),
        );
        let label = rect(&blocks, "area");
        assert!(label.top >= panel_bottom);
        assert_eq!(
            top_area_bottom(&panels, &[&area], VIEW),
            label.top + label.height
        );
        // Text in the middle or at the bottom takes no room at the top; a hidden label neither.
        let middle = text("notice", HudAnchor::Center);
        let low = text("hint", HudAnchor::BottomLeft);
        let mut hidden = text("area", HudAnchor::TopLeft);
        hidden.visible = false;
        assert_eq!(
            top_area_bottom(&panels, &[&middle, &low, &hidden], VIEW),
            panel_bottom
        );
        // Nothing shown at the top: nothing reserved.
        assert_eq!(top_area_bottom(&UiPanels::default(), &[&middle], VIEW), 0.0);
        // In a short view the panel shrinks and the label follows it up.
        let short = Vec2::new(1264.0, 400.0);
        let short_label = rect(
            &layout(
                std::slice::from_ref(&area),
                short,
                hud_occupied_by_panels(&panels, short),
            ),
            "area",
        );
        assert_eq!(
            top_area_bottom(&panels, &[&area], short),
            short_label.top + short_label.height
        );
    }

    #[test]
    fn a_bottom_left_panel_sits_on_the_bottom_edge_and_lifts_the_bottom_left_text() {
        use crate::{PanelAnchor, PanelDirection, UiButtonEntry, UiPanel, UiPanels};
        const ENTRIES: &[UiButtonEntry] = &[UiButtonEntry {
            id: "a",
            label: "A",
            command_line: "x.a",
        }];
        let mut panels = UiPanels::default();
        for id in ["chat_a", "chat_b"] {
            panels.register(UiPanel {
                id,
                title: None,
                anchor: PanelAnchor::BottomLeft,
                direction: PanelDirection::Column,
                entries: ENTRIES,
                visible: true,
            });
        }
        let layouts = panels.layouts(VIEW);
        let (first, second) = (&layouts[0].1.bounds, &layouts[1].1.bounds);
        assert_eq!(first.top + first.height, 720.0 - PANEL_MARGIN);
        assert_eq!(second.top + second.height, first.top - PANEL_GAP);
        let occupied = hud_occupied_by_panels(&panels, VIEW);
        let line = text("rows", HudAnchor::BottomLeft);
        let blocks = layout(std::slice::from_ref(&line), VIEW, occupied);
        let rows = rect(&blocks, "rows");
        assert_eq!(rows.top + rows.height, second.top - PANEL_GAP);
        // A bottom panel takes no room at the top.
        assert_eq!(top_area_bottom(&panels, &[], VIEW), 0.0);
    }
}
