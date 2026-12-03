//! UI toolkit for modules: a panel of text fields and buttons that run command lines.
//!
//! A module declares a panel with [`AppUiExt::register_panel`]: an id, an optional title, where
//! it sits ([`PanelAnchor`]), which way its buttons run ([`PanelDirection`]) and the buttons
//! ([`UiButtonEntry`]: id, label, command line). The engine draws it (today with `bevy_ui`) and a
//! click runs the entry's command line through the command registry, exactly like a script
//! line, so every button is drivable by scripts (`ui.press <panel> <entry>`) and the browser
//! bridge. A module shows and hides its panel with [`UiPanels::set_visible`] or the commands
//! `ui.show_panel` / `ui.hide_panel`.
//!
//! **Text fields** ([`UiTextField`], decided 2026-11-27, crawler plan CE2; added to a registered
//! panel with [`AppUiExt::register_text_fields`], so panels declared before fields existed keep
//! compiling): a one-line field above the panel's buttons (a login name, later chat and prices). Typing goes into the field that has
//! the keyboard focus (a click on it, or `ui.focus_field`); while a field has the focus no input
//! action runs, so typing `w` does not walk. Enter (or a button running `ui.submit_field`) runs
//! the field's `submit_command` with the text appended as its last argument. What a field holds is
//! [`UiTextFields`] (read it, never write it from a module: the engine mirrors the real widget
//! there). Native typing and IME go through Bevy's text input widget; in a browser the engine puts
//! a real page `<input>` over the field, so phones show their on-screen keyboard and IMEs work.
//!
//! **Layout is computed from what is shown**, in the pure function [`compute_panel_layout`]:
//! sizes and positions come only from the visible entries and the viewport, so hiding a button
//! re-flows its siblings and a narrow view shrinks the buttons. The sandbox toolbar is a panel
//! built with this same toolkit.

use std::collections::{BTreeMap, BTreeSet};

use bevy::prelude::*;

/// Space between the view's edge and a panel, in logical pixels.
pub const PANEL_MARGIN: f32 = 12.0;
/// Space between two buttons.
pub const PANEL_GAP: f32 = 8.0;
/// Height of a button (it shrinks in a column that does not fit the view, down to
/// [`MIN_BUTTON_HEIGHT`]).
pub const BUTTON_HEIGHT: f32 = 36.0;
/// Smallest button height of a column squeezed into a short view.
pub const MIN_BUTTON_HEIGHT: f32 = 12.0;
/// Buttons of a row are at most this wide; they shrink when the view is too narrow.
pub const ROW_MAX_BUTTON_WIDTH: f32 = 150.0;
/// Buttons of a column are this wide, or as wide as the view allows.
pub const COLUMN_BUTTON_WIDTH: f32 = 220.0;
/// Height of the title line above the buttons, when a panel has a title.
pub const TITLE_HEIGHT: f32 = 28.0;

/// Where a panel sits in the view.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PanelAnchor {
    TopLeft,
    TopRight,
    /// The bottom left corner; several panels stack upward from the bottom edge.
    BottomLeft,
    Center,
}

/// Which way a panel's buttons run.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PanelDirection {
    Row,
    Column,
}

/// One button: a stable id (for commands and entity names), the label shown, and the command
/// line it runs.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct UiButtonEntry {
    pub id: &'static str,
    pub label: &'static str,
    pub command_line: &'static str,
}

/// One text field: a stable id, the grey hint shown while it is empty, the most characters it
/// takes, and the command it submits to.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct UiTextField {
    pub id: &'static str,
    pub placeholder: &'static str,
    pub max_chars: usize,
    /// Submitting runs `<submit_command> <text>` (text as one last argument, spaces kept).
    pub submit_command: &'static str,
    /// Empty the field after it was submitted (a chat line); keep it otherwise (a login name).
    pub clear_on_submit: bool,
    /// The command line an empty (or only blank) field runs when it is submitted (Enter or a
    /// button that runs `ui.submit_field`), so the player learns why nothing happened (a login
    /// screen: "type a name first"). `None`: an empty field submits nothing (a chat line).
    /// Decided 2026-11-29: "Log in" on an empty name did nothing visible.
    pub empty_submit_line: Option<&'static str>,
}

/// What a module declares for one panel.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct UiPanel {
    /// Unique id, one word (`pause_menu`).
    pub id: &'static str,
    /// Heading above the buttons, if any.
    pub title: Option<&'static str>,
    pub anchor: PanelAnchor,
    pub direction: PanelDirection,
    /// Every button, in display order. Entry ids are unique within the panel.
    pub entries: &'static [UiButtonEntry],
    /// Whether the panel is shown from the start.
    pub visible: bool,
}

/// A rectangle in logical pixels from the view's top-left corner.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PanelRect {
    pub left: f32,
    pub top: f32,
    pub width: f32,
    pub height: f32,
}

/// Where one button goes.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ButtonRect {
    pub id: &'static str,
    pub rect: PanelRect,
}

/// Where one text field goes.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct FieldRect {
    pub id: &'static str,
    pub rect: PanelRect,
}

/// Where everything of one panel goes. Empty (no fields, no buttons, no title) when nothing is
/// visible.
#[derive(Clone, Debug, PartialEq)]
pub struct PanelLayout {
    /// The whole panel: title, fields and buttons.
    pub bounds: PanelRect,
    pub title: Option<PanelRect>,
    pub fields: Vec<FieldRect>,
    pub buttons: Vec<ButtonRect>,
}

impl PanelLayout {
    /// True when the panel shows nothing.
    pub fn is_empty(&self) -> bool {
        self.fields.is_empty() && self.buttons.is_empty()
    }

    /// Moves everything down by `by` pixels.
    pub fn shift_down(&mut self, by: f32) {
        self.bounds.top += by;
        if let Some(title) = &mut self.title {
            title.top += by;
        }
        for field in &mut self.fields {
            field.rect.top += by;
        }
        for button in &mut self.buttons {
            button.rect.top += by;
        }
    }
}

/// The entries that are not hidden, in panel order.
pub fn visible_entries(
    entries: &[UiButtonEntry],
    hidden: &BTreeSet<&'static str>,
) -> Vec<UiButtonEntry> {
    entries
        .iter()
        .filter(|entry| !hidden.contains(entry.id))
        .copied()
        .collect()
}

/// Lays a panel out in `viewport` (width, height). Pure: positions come only from the fields and
/// entries passed in and the viewport size, so a hidden entry leaves no gap. Every field and
/// button takes one slot, fields first. A row shares the width equally (at most
/// [`ROW_MAX_BUTTON_WIDTH`] each); a column has slots of [`COLUMN_BUTTON_WIDTH`] whose height
/// shrinks if the column would not fit the view.
pub fn compute_panel_layout(
    fields: &[UiTextField],
    entries: &[UiButtonEntry],
    has_title: bool,
    anchor: PanelAnchor,
    direction: PanelDirection,
    viewport: Vec2,
) -> PanelLayout {
    if fields.is_empty() && entries.is_empty() {
        return PanelLayout {
            bounds: PanelRect {
                left: 0.0,
                top: 0.0,
                width: 0.0,
                height: 0.0,
            },
            title: None,
            fields: Vec::new(),
            buttons: Vec::new(),
        };
    }
    let count = (fields.len() + entries.len()) as f32;
    let title_block = if has_title {
        TITLE_HEIGHT + PANEL_GAP
    } else {
        0.0
    };
    let (button_width, button_height) = match direction {
        PanelDirection::Row => {
            let room = viewport.x - 2.0 * PANEL_MARGIN - PANEL_GAP * (count - 1.0);
            (
                (room / count).clamp(0.0, ROW_MAX_BUTTON_WIDTH),
                BUTTON_HEIGHT,
            )
        }
        PanelDirection::Column => {
            let room = viewport.y - 2.0 * PANEL_MARGIN - title_block - PANEL_GAP * (count - 1.0);
            (
                (viewport.x - 2.0 * PANEL_MARGIN).clamp(0.0, COLUMN_BUTTON_WIDTH),
                (room / count).clamp(MIN_BUTTON_HEIGHT, BUTTON_HEIGHT),
            )
        }
    };
    let (buttons_width, buttons_height) = match direction {
        PanelDirection::Row => (
            count * button_width + PANEL_GAP * (count - 1.0),
            button_height,
        ),
        PanelDirection::Column => (
            button_width,
            count * button_height + PANEL_GAP * (count - 1.0),
        ),
    };
    let size = Vec2::new(buttons_width, title_block + buttons_height);
    let origin = match anchor {
        PanelAnchor::TopLeft => Vec2::new(PANEL_MARGIN, PANEL_MARGIN),
        PanelAnchor::TopRight => Vec2::new(viewport.x - PANEL_MARGIN - size.x, PANEL_MARGIN),
        PanelAnchor::BottomLeft => Vec2::new(PANEL_MARGIN, viewport.y - PANEL_MARGIN - size.y),
        PanelAnchor::Center => (viewport - size) / 2.0,
    };
    // The rectangle of slot `index` (fields take the first slots, buttons the rest).
    let slot = |index: usize| {
        let step = index as f32;
        let (left, top) = match direction {
            PanelDirection::Row => (
                origin.x + step * (button_width + PANEL_GAP),
                origin.y + title_block,
            ),
            PanelDirection::Column => (
                origin.x,
                origin.y + title_block + step * (button_height + PANEL_GAP),
            ),
        };
        PanelRect {
            left,
            top,
            width: button_width,
            height: button_height,
        }
    };
    let fields_shown = fields
        .iter()
        .enumerate()
        .map(|(index, field)| FieldRect {
            id: field.id,
            rect: slot(index),
        })
        .collect();
    let buttons = entries
        .iter()
        .enumerate()
        .map(|(index, entry)| ButtonRect {
            id: entry.id,
            rect: slot(fields.len() + index),
        })
        .collect();
    PanelLayout {
        bounds: PanelRect {
            left: origin.x,
            top: origin.y,
            width: size.x,
            height: size.y,
        },
        title: has_title.then_some(PanelRect {
            left: origin.x,
            top: origin.y,
            width: size.x,
            height: TITLE_HEIGHT,
        }),
        fields: fields_shown,
        buttons,
    }
}

/// A panel and what can change about it while the game runs.
#[derive(Debug, Clone)]
struct PanelState {
    panel: UiPanel,
    visible: bool,
    hidden_entries: BTreeSet<&'static str>,
    /// Another window is on top ([`UiPanels::set_covered`]): not drawn, though still visible.
    covered: bool,
    /// Added with [`UiPanels::add_text_fields`]; shown before the buttons.
    text_fields: &'static [UiTextField],
}

/// Every panel of the app (a Bevy resource). Changing it (show, hide) makes the engine rebuild the
/// UI. Created by [`AppUiExt::register_panel`].
#[derive(Resource, Default, Debug)]
pub struct UiPanels {
    panels: BTreeMap<&'static str, PanelState>,
    /// Whether debug panels are drawn (F1, `ui.toggle_debug`). Off by default.
    debug_shown: bool,
}

/// Panels whose id ends with this suffix are debug panels (test buttons): they are drawn only
/// while [`UiPanels::debug_shown`] is on, however their own `visible` flag is set. Decided
/// 2026-12-01: debug UI is hidden by default and F1 toggles it.
pub const DEBUG_PANEL_SUFFIX: &str = "_test";

impl UiPanels {
    /// Adds a panel.
    ///
    /// # Panics
    /// If the id is empty, has whitespace, or is registered twice; or if two entries of the panel
    /// share an id or an entry id is empty/has whitespace (bugs to fix in code, like command ids).
    pub fn register(&mut self, panel: UiPanel) {
        let is_word = |id: &str| !id.is_empty() && !id.contains(char::is_whitespace);
        assert!(
            is_word(panel.id),
            "UiPanels::register: invalid panel id `{}`; an id is one word like `pause_menu`",
            panel.id
        );
        assert!(
            !self.panels.contains_key(panel.id),
            "UiPanels::register: panel `{}` is registered twice; panel ids must be unique",
            panel.id
        );
        let mut seen = BTreeSet::new();
        for entry in panel.entries {
            assert!(
                is_word(entry.id),
                "UiPanels::register: panel `{}` has an invalid entry id `{}`",
                panel.id,
                entry.id
            );
            assert!(
                seen.insert(entry.id),
                "UiPanels::register: panel `{}` lists entry `{}` twice; entry ids must be unique",
                panel.id,
                entry.id
            );
        }
        self.panels.insert(
            panel.id,
            PanelState {
                panel,
                visible: panel.visible,
                hidden_entries: BTreeSet::new(),
                text_fields: &[],
                covered: false,
            },
        );
    }

    /// Gives a registered panel its text fields (shown before its buttons, in this order). A panel
    /// gets its fields in one call.
    ///
    /// # Panics
    /// If the panel is not registered or already has fields, or a field's id or submit command is
    /// not one word, takes 0 characters, or shares an id with another field or entry of the panel.
    pub fn add_text_fields(&mut self, panel: &'static str, fields: &'static [UiTextField]) {
        let is_word = |id: &str| !id.is_empty() && !id.contains(char::is_whitespace);
        let Some(state) = self.panels.get_mut(panel) else {
            panic!(
                "UiPanels::add_text_fields: panel `{panel}` is not registered; register the panel first"
            );
        };
        assert!(
            state.text_fields.is_empty(),
            "UiPanels::add_text_fields: panel `{panel}` already has text fields; give them in one call"
        );
        let mut seen: BTreeSet<&str> = state.panel.entries.iter().map(|entry| entry.id).collect();
        for field in fields {
            assert!(
                is_word(field.id) && is_word(field.submit_command),
                "UiPanels::add_text_fields: panel `{panel}` has a text field with an invalid id `{}` \
                 or submit command `{}` (both one word)",
                field.id,
                field.submit_command
            );
            assert!(
                field.max_chars > 0,
                "UiPanels::add_text_fields: text field `{panel}/{}` takes 0 characters; set max_chars",
                field.id
            );
            assert!(
                seen.insert(field.id),
                "UiPanels::add_text_fields: panel `{panel}` lists `{}` twice; field and entry ids must be unique",
                field.id
            );
        }
        state.text_fields = fields;
    }

    /// Where every shown panel goes, in id order: each one's own [`compute_panel_layout`], and
    /// panels at the same top corner stacked downward and panels at the bottom left stacked upward (in
    /// id order, [`PANEL_GAP`] apart) so they never overlap; a hidden or empty panel takes no place. Centered panels do not stack. Pure.
    pub fn layouts(&self, viewport: Vec2) -> Vec<(&'static str, PanelLayout)> {
        let mut below_left = 0.0;
        let mut below_right = 0.0;
        // The height already taken above the bottom edge by bottom-left panels.
        let mut above_bottom_left = 0.0;
        let mut layouts = Vec::new();
        for id in self.ids() {
            let Some(panel) = self.panel(id).filter(|_| self.is_drawn(id)) else {
                continue;
            };
            let mut layout = compute_panel_layout(
                self.text_fields(id),
                &self.visible_entries(id),
                panel.title.is_some(),
                panel.anchor,
                panel.direction,
                viewport,
            );
            if layout.is_empty() {
                continue;
            }
            if panel.anchor == PanelAnchor::BottomLeft {
                layout.shift_down(-above_bottom_left);
                above_bottom_left += layout.bounds.height + PANEL_GAP;
            }
            let below = match panel.anchor {
                PanelAnchor::TopLeft => Some(&mut below_left),
                PanelAnchor::TopRight => Some(&mut below_right),
                PanelAnchor::BottomLeft | PanelAnchor::Center => None,
            };
            if let Some(below) = below {
                layout.shift_down(*below);
                *below += layout.bounds.height + PANEL_GAP;
            }
            layouts.push((id, layout));
        }
        layouts
    }

    /// Whether debug panels (ids ending in [`DEBUG_PANEL_SUFFIX`]) are drawn.
    pub fn debug_shown(&self) -> bool {
        self.debug_shown
    }

    /// Shows or hides every debug panel at once.
    pub fn set_debug_shown(&mut self, shown: bool) {
        self.debug_shown = shown;
    }

    /// Whether the panel is drawn: visible, not covered, and a debug panel only while debug is
    /// shown.
    pub fn is_drawn(&self, id: &str) -> bool {
        self.is_visible(id)
            && !self.panels.get(id).is_some_and(|state| state.covered)
            && (self.debug_shown || !id.ends_with(DEBUG_PANEL_SUFFIX))
    }

    /// Covers or uncovers a panel: while another window is on top (a settings window over a pause
    /// menu) the panel is not drawn, but its owner still sees it as visible.
    pub fn set_covered(&mut self, id: &str, covered: bool) -> Result<(), String> {
        self.state_mut(id)?.covered = covered;
        Ok(())
    }

    /// Adds a button to a panel another plugin registered, before the entry `before` (at the end
    /// if `None`). For use from `Plugin::finish`, when every panel exists.
    pub fn insert_entry(
        &mut self,
        id: &str,
        before: Option<&str>,
        entry: UiButtonEntry,
    ) -> Result<(), String> {
        if self.entry(id, entry.id).is_ok() {
            return Err(format!("panel `{id}` already has an entry `{}`", entry.id));
        }
        let before = before.map(|name| self.entry_id(id, name)).transpose()?;
        let state = self.state_mut(id)?;
        let mut entries = state.panel.entries.to_vec();
        let at = before
            .and_then(|name| entries.iter().position(|other| other.id == name))
            .unwrap_or(entries.len());
        entries.insert(at, entry);
        // Entry lists are `&'static`; a panel grows a handful of times, once at startup.
        state.panel.entries = Box::leak(entries.into_boxed_slice());
        Ok(())
    }

    /// Every title and button label of every panel (the engine checks their `{key:..}` names).
    pub fn labels(&self) -> Vec<&'static str> {
        self.panels
            .values()
            .flat_map(|state| {
                state
                    .panel
                    .title
                    .into_iter()
                    .chain(state.panel.entries.iter().map(|entry| entry.label))
            })
            .collect()
    }

    /// All panel ids, sorted.
    pub fn ids(&self) -> Vec<&'static str> {
        self.panels.keys().copied().collect()
    }

    /// The declaration of a panel.
    pub fn panel(&self, id: &str) -> Option<UiPanel> {
        self.panels.get(id).map(|state| state.panel)
    }

    /// Whether the panel is shown. `false` for an unknown id.
    pub fn is_visible(&self, id: &str) -> bool {
        self.panels.get(id).is_some_and(|state| state.visible)
    }

    /// Shows or hides a panel.
    pub fn set_visible(&mut self, id: &str, visible: bool) -> Result<(), String> {
        let state = self.state_mut(id)?;
        if state.visible != visible {
            state.visible = visible;
        }
        Ok(())
    }

    /// The entries of the panel that are not hidden, in order. Empty for an unknown id.
    pub fn visible_entries(&self, id: &str) -> Vec<UiButtonEntry> {
        self.panels
            .get(id)
            .map(|state| visible_entries(state.panel.entries, &state.hidden_entries))
            .unwrap_or_default()
    }

    /// The text fields of a panel (all of a panel's fields are shown with it). Empty for an
    /// unknown id.
    pub fn text_fields(&self, id: &str) -> &'static [UiTextField] {
        self.panels
            .get(id)
            .map(|state| state.text_fields)
            .unwrap_or_default()
    }

    /// The text field `field` of panel `panel`, or an error listing the panel's fields.
    pub fn text_field(&self, panel: &str, field: &str) -> Result<UiTextField, String> {
        let state = self.state(panel)?;
        state
            .text_fields
            .iter()
            .find(|candidate| candidate.id == field)
            .copied()
            .ok_or_else(|| {
                let ids: Vec<&str> = state.text_fields.iter().map(|f| f.id).collect();
                format!(
                    "panel `{panel}` has no text field `{field}`; text fields: {}",
                    if ids.is_empty() {
                        "none".to_string()
                    } else {
                        ids.join(", ")
                    }
                )
            })
    }

    /// Hides one entry (the others re-flow). Hiding a hidden entry is fine.
    pub fn hide_entry(&mut self, id: &str, entry: &str) -> Result<(), String> {
        let entry_id = self.entry_id(id, entry)?;
        self.state_mut(id)?.hidden_entries.insert(entry_id);
        Ok(())
    }

    /// Shows a hidden entry again, in its place.
    pub fn show_entry(&mut self, id: &str, entry: &str) -> Result<(), String> {
        let entry_id = self.entry_id(id, entry)?;
        self.state_mut(id)?.hidden_entries.remove(entry_id);
        Ok(())
    }

    /// The entry called `entry` of panel `id`, or an error listing the valid ids.
    pub fn entry(&self, id: &str, entry: &str) -> Result<UiButtonEntry, String> {
        let state = self.state(id)?;
        state
            .panel
            .entries
            .iter()
            .find(|candidate| candidate.id == entry)
            .copied()
            .ok_or_else(|| {
                let ids: Vec<&str> = state.panel.entries.iter().map(|e| e.id).collect();
                format!(
                    "panel `{id}` has no entry `{entry}`; entries: {}",
                    ids.join(", ")
                )
            })
    }

    /// Command ids that panel entries run and `is_registered` rejects, with the panel and entry:
    /// the engine's startup check.
    pub fn entries_with_unknown_commands(
        &self,
        is_registered: impl Fn(&str) -> bool,
    ) -> Vec<(String, String)> {
        let mut unknown = Vec::new();
        for state in self.panels.values() {
            for entry in state.panel.entries {
                let command_id = entry.command_line.split_whitespace().next().unwrap_or("");
                if !is_registered(command_id) {
                    unknown.push((
                        format!("{}/{}", state.panel.id, entry.id),
                        command_id.to_string(),
                    ));
                }
            }
            for field in state.text_fields {
                if !is_registered(field.submit_command) {
                    unknown.push((
                        format!("{}/{}", state.panel.id, field.id),
                        field.submit_command.to_string(),
                    ));
                }
                let empty_command = field
                    .empty_submit_line
                    .and_then(|line| line.split_whitespace().next());
                if let Some(command_id) = empty_command
                    && !is_registered(command_id)
                {
                    unknown.push((
                        format!("{}/{} (empty submit)", state.panel.id, field.id),
                        command_id.to_string(),
                    ));
                }
            }
        }
        unknown
    }

    fn entry_id(&self, id: &str, entry: &str) -> Result<&'static str, String> {
        self.entry(id, entry).map(|found| found.id)
    }

    fn state(&self, id: &str) -> Result<&PanelState, String> {
        self.panels.get(id).ok_or_else(|| {
            let ids: Vec<&str> = self.panels.keys().copied().collect();
            format!("no panel `{id}`; panels: {}", ids.join(", "))
        })
    }

    fn state_mut(&mut self, id: &str) -> Result<&mut PanelState, String> {
        if !self.panels.contains_key(id) {
            return Err(self.state(id).err().unwrap_or_default());
        }
        Ok(self.panels.get_mut(id).expect("checked above"))
    }
}

/// Adds `register_panel` to Bevy's `App`, so a module's plugin can declare its panels.
pub trait AppUiExt {
    /// Registers a panel, creating [`UiPanels`] if needed. See [`UiPanels::register`].
    fn register_panel(&mut self, panel: UiPanel) -> &mut Self;
    /// Gives a registered panel its text fields. See [`UiPanels::add_text_fields`].
    fn register_text_fields(
        &mut self,
        panel: &'static str,
        fields: &'static [UiTextField],
    ) -> &mut Self;
}

impl AppUiExt for App {
    fn register_panel(&mut self, panel: UiPanel) -> &mut Self {
        self.init_resource::<UiPanels>();
        self.world_mut().resource_mut::<UiPanels>().register(panel);
        self
    }

    fn register_text_fields(
        &mut self,
        panel: &'static str,
        fields: &'static [UiTextField],
    ) -> &mut Self {
        self.init_resource::<UiPanels>();
        self.world_mut()
            .resource_mut::<UiPanels>()
            .add_text_fields(panel, fields);
        self
    }
}

/// What every text field holds and which one has the keyboard focus (a Bevy resource the engine
/// keeps up to date from the real widgets; modules read it). Keys are `(panel, field)`.
#[derive(Resource, Default, Debug, Clone, PartialEq, Eq)]
pub struct UiTextFields {
    pub texts: BTreeMap<(&'static str, &'static str), String>,
    pub focused: Option<(&'static str, &'static str)>,
}

impl UiTextFields {
    /// The text of a field (empty when it was never typed in).
    pub fn text(&self, panel: &str, field: &str) -> &str {
        self.texts
            .iter()
            .find(|((p, f), _)| *p == panel && *f == field)
            .map_or("", |(_, text)| text.as_str())
    }

    /// True while some field has the keyboard focus: input actions do not run then.
    pub fn is_typing(&self) -> bool {
        self.focused.is_some()
    }
}

/// The command line a submitted field runs: `<submit_command> <text>`; for an empty (or only
/// blank) text the field's `empty_submit_line`, or `None` (nothing runs).
pub fn text_field_submit_line(field: &UiTextField, text: &str) -> Option<String> {
    let text = text.trim();
    if text.is_empty() {
        return field.empty_submit_line.map(str::to_string);
    }
    Some(format!("{} {text}", field.submit_command))
}

/// `text` cut to the field's `max_chars` characters and to one line (what a field can hold).
pub fn fit_text_field(field: &UiTextField, text: &str) -> String {
    text.chars()
        .filter(|c| *c != '\n' && *c != '\r')
        .take(field.max_chars)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    const ENTRIES: &[UiButtonEntry] = &[
        UiButtonEntry {
            id: "a",
            label: "A",
            command_line: "x.a",
        },
        UiButtonEntry {
            id: "b",
            label: "B",
            command_line: "x.b",
        },
        UiButtonEntry {
            id: "c",
            label: "C",
            command_line: "x.c",
        },
    ];
    const WIDE: Vec2 = Vec2::new(1280.0, 720.0);

    fn panel(direction: PanelDirection, anchor: PanelAnchor) -> UiPanel {
        UiPanel {
            id: "menu",
            title: Some("Menu"),
            anchor,
            direction,
            entries: ENTRIES,
            visible: false,
        }
    }

    fn ids(layout: &PanelLayout) -> Vec<&'static str> {
        layout.buttons.iter().map(|button| button.id).collect()
    }

    #[test]
    fn a_row_shows_entries_in_order_at_full_width_from_the_corner() {
        let layout = compute_panel_layout(
            &[],
            ENTRIES,
            false,
            PanelAnchor::TopLeft,
            PanelDirection::Row,
            WIDE,
        );
        assert_eq!(ids(&layout), ["a", "b", "c"]);
        assert!(
            layout
                .buttons
                .iter()
                .all(|b| b.rect.width == ROW_MAX_BUTTON_WIDTH)
        );
        assert_eq!(layout.buttons[0].rect.left, PANEL_MARGIN);
        assert_eq!(layout.buttons[0].rect.top, PANEL_MARGIN);
        assert_eq!(layout.title, None);
    }

    #[test]
    fn hiding_an_entry_reflows_the_others_without_a_gap() {
        let hidden = BTreeSet::from(["b"]);
        let shown = visible_entries(ENTRIES, &hidden);
        let layout = compute_panel_layout(
            &[],
            &shown,
            false,
            PanelAnchor::TopLeft,
            PanelDirection::Row,
            WIDE,
        );
        assert_eq!(ids(&layout), ["a", "c"]);
        for pair in layout.buttons.windows(2) {
            assert_eq!(
                pair[1].rect.left,
                pair[0].rect.left + pair[0].rect.width + PANEL_GAP,
                "buttons must sit next to each other: {pair:?}"
            );
        }
    }

    #[test]
    fn row_buttons_shrink_to_fit_a_narrow_view() {
        let narrow = Vec2::new(300.0, 720.0);
        let layout = compute_panel_layout(
            &[],
            ENTRIES,
            false,
            PanelAnchor::TopLeft,
            PanelDirection::Row,
            narrow,
        );
        let last = layout.buttons.last().expect("three buttons");
        assert!(layout.buttons[0].rect.width < ROW_MAX_BUTTON_WIDTH);
        assert_eq!(last.rect.left + last.rect.width + PANEL_MARGIN, narrow.x);
    }

    #[test]
    fn a_top_right_row_ends_at_the_right_margin() {
        let layout = compute_panel_layout(
            &[],
            ENTRIES,
            false,
            PanelAnchor::TopRight,
            PanelDirection::Row,
            WIDE,
        );
        let last = layout.buttons.last().unwrap();
        assert_eq!(last.rect.left + last.rect.width, WIDE.x - PANEL_MARGIN);
    }

    #[test]
    fn a_centered_column_is_centered_with_a_title_above_its_buttons() {
        let layout = compute_panel_layout(
            &[],
            ENTRIES,
            true,
            PanelAnchor::Center,
            PanelDirection::Column,
            WIDE,
        );
        let bounds = layout.bounds;
        assert!((bounds.left + bounds.width / 2.0 - WIDE.x / 2.0).abs() < 1e-3);
        assert!((bounds.top + bounds.height / 2.0 - WIDE.y / 2.0).abs() < 1e-3);
        let title = layout.title.expect("the panel has a title");
        assert_eq!(title.top, bounds.top);
        assert_eq!(
            layout.buttons[0].rect.top,
            bounds.top + TITLE_HEIGHT + PANEL_GAP
        );
        assert!(
            layout
                .buttons
                .iter()
                .all(|b| b.rect.width == COLUMN_BUTTON_WIDTH)
        );
        assert_eq!(
            layout.buttons[1].rect.top,
            layout.buttons[0].rect.top + BUTTON_HEIGHT + PANEL_GAP
        );
    }

    #[test]
    fn a_column_in_a_short_view_shrinks_its_buttons_but_not_below_the_minimum() {
        let short = Vec2::new(800.0, 140.0);
        let layout = compute_panel_layout(
            &[],
            ENTRIES,
            false,
            PanelAnchor::TopLeft,
            PanelDirection::Column,
            short,
        );
        let height = layout.buttons[0].rect.height;
        assert!(
            (MIN_BUTTON_HEIGHT..BUTTON_HEIGHT).contains(&height),
            "{height}"
        );
        let last = layout.buttons.last().unwrap();
        assert!(last.rect.top + last.rect.height + PANEL_MARGIN <= short.y + 1e-3);
        let tiny = Vec2::new(800.0, 20.0);
        let layout = compute_panel_layout(
            &[],
            ENTRIES,
            false,
            PanelAnchor::TopLeft,
            PanelDirection::Column,
            tiny,
        );
        assert_eq!(layout.buttons[0].rect.height, MIN_BUTTON_HEIGHT);
    }

    #[test]
    fn no_visible_entry_gives_an_empty_layout_with_no_title() {
        let layout = compute_panel_layout(
            &[],
            &[],
            true,
            PanelAnchor::Center,
            PanelDirection::Column,
            WIDE,
        );
        assert!(layout.buttons.is_empty());
        assert_eq!(layout.title, None);
    }

    const NAME_FIELD: UiTextField = UiTextField {
        id: "name",
        placeholder: "Name",
        max_chars: 5,
        submit_command: "x.login",
        clear_on_submit: false,
        empty_submit_line: None,
    };

    #[test]
    fn fields_take_the_first_slots_and_buttons_follow_without_a_gap() {
        let layout = compute_panel_layout(
            &[NAME_FIELD],
            &ENTRIES[..2],
            true,
            PanelAnchor::Center,
            PanelDirection::Column,
            WIDE,
        );
        assert_eq!(layout.fields.len(), 1);
        let field = layout.fields[0].rect;
        assert_eq!(field.width, COLUMN_BUTTON_WIDTH);
        assert_eq!(
            layout.buttons[0].rect.top,
            field.top + field.height + PANEL_GAP
        );
        let without = compute_panel_layout(
            &[],
            &ENTRIES[..2],
            true,
            PanelAnchor::Center,
            PanelDirection::Column,
            WIDE,
        );
        assert!(layout.bounds.height > without.bounds.height);
        let only_field = compute_panel_layout(
            &[NAME_FIELD],
            &[],
            false,
            PanelAnchor::TopLeft,
            PanelDirection::Row,
            WIDE,
        );
        assert!(!only_field.is_empty() && only_field.buttons.is_empty());
    }

    #[test]
    fn a_field_submits_its_trimmed_text_and_an_empty_one_submits_nothing() {
        assert_eq!(
            text_field_submit_line(&NAME_FIELD, " alice "),
            Some("x.login alice".to_string())
        );
        assert_eq!(text_field_submit_line(&NAME_FIELD, "   "), None);
        let hinted = UiTextField {
            empty_submit_line: Some("x.hint type a name"),
            ..NAME_FIELD
        };
        assert_eq!(
            text_field_submit_line(&hinted, " "),
            Some("x.hint type a name".to_string())
        );
        assert_eq!(
            text_field_submit_line(&hinted, "bo"),
            Some("x.login bo".to_string())
        );
        assert_eq!(fit_text_field(&NAME_FIELD, "abcdefgh"), "abcde");
        assert_eq!(fit_text_field(&NAME_FIELD, "a\nb"), "ab");
        let mut fields = UiTextFields::default();
        assert_eq!(fields.text("login", "name"), "");
        fields.texts.insert(("login", "name"), "bob".to_string());
        assert_eq!(fields.text("login", "name"), "bob");
        assert!(!fields.is_typing());
    }

    #[test]
    fn a_panel_finds_its_text_fields_and_names_the_valid_ones() {
        const FIELDS: &[UiTextField] = &[NAME_FIELD];
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Column, PanelAnchor::Center));
        panels.add_text_fields("menu", FIELDS);
        assert_eq!(panels.text_field("menu", "name").unwrap().max_chars, 5);
        let error = panels.text_field("menu", "nam").unwrap_err();
        assert!(error.contains("text fields: name"), "{error}");
        let unknown =
            panels.entries_with_unknown_commands(|id| id.starts_with("x.") && id != "x.login");
        assert_eq!(
            unknown,
            vec![("menu/name".to_string(), "x.login".to_string())]
        );
    }

    #[test]
    #[should_panic(expected = "lists `a` twice")]
    fn a_field_cannot_share_an_id_with_an_entry() {
        const CLASH: &[UiTextField] = &[UiTextField {
            id: "a",
            ..NAME_FIELD
        }];
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Row, PanelAnchor::TopLeft));
        panels.add_text_fields("menu", CLASH);
    }

    #[test]
    #[should_panic(expected = "field and entry ids must be unique")]
    fn a_field_cannot_share_an_id_with_another_field() {
        const TWICE: &[UiTextField] = &[NAME_FIELD, NAME_FIELD];
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Row, PanelAnchor::TopLeft));
        panels.add_text_fields("menu", TWICE);
    }

    #[test]
    fn registering_and_changing_panels() {
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Column, PanelAnchor::Center));
        assert!(
            !panels.is_visible("menu"),
            "hidden unless the panel says visible"
        );
        panels.set_visible("menu", true).unwrap();
        assert!(panels.is_visible("menu"));
        panels.hide_entry("menu", "b").unwrap();
        let shown: Vec<&str> = panels
            .visible_entries("menu")
            .iter()
            .map(|e| e.id)
            .collect();
        assert_eq!(shown, ["a", "c"]);
        panels.show_entry("menu", "b").unwrap();
        assert_eq!(panels.visible_entries("menu").len(), 3);
        assert_eq!(panels.entry("menu", "c").unwrap().command_line, "x.c");
    }

    #[test]
    fn a_covered_panel_is_visible_but_not_drawn_and_entries_can_be_inserted() {
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Column, PanelAnchor::Center));
        panels.set_visible("menu", true).unwrap();
        panels.set_covered("menu", true).unwrap();
        assert!(panels.is_visible("menu") && !panels.is_drawn("menu"));
        panels.set_covered("menu", false).unwrap();
        assert!(panels.is_drawn("menu"));
        let extra = UiButtonEntry {
            id: "x",
            label: "X",
            command_line: "x.x",
        };
        panels.insert_entry("menu", Some("b"), extra).unwrap();
        let ids: Vec<&str> = panels
            .visible_entries("menu")
            .iter()
            .map(|e| e.id)
            .collect();
        assert_eq!(ids, ["a", "x", "b", "c"]);
        assert!(panels.insert_entry("menu", None, extra).is_err());
    }

    #[test]
    fn mistakes_list_the_valid_choices() {
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Row, PanelAnchor::TopLeft));
        let error = panels.set_visible("menue", true).unwrap_err();
        assert!(error.contains("no panel `menue`; panels: menu"), "{error}");
        let error = panels.hide_entry("menu", "z").unwrap_err();
        assert!(
            error.contains("panel `menu` has no entry `z`; entries: a, b, c"),
            "{error}"
        );
        assert!(!panels.is_visible("nope"));
    }

    #[test]
    #[should_panic(expected = "registered twice")]
    fn a_panel_id_cannot_be_registered_twice() {
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Row, PanelAnchor::TopLeft));
        panels.register(panel(PanelDirection::Row, PanelAnchor::TopLeft));
    }

    #[test]
    #[should_panic(expected = "lists entry `a` twice")]
    fn an_entry_id_cannot_repeat_inside_a_panel() {
        const TWICE: &[UiButtonEntry] = &[ENTRIES[0], ENTRIES[0]];
        let mut panels = UiPanels::default();
        panels.register(UiPanel {
            entries: TWICE,
            ..panel(PanelDirection::Row, PanelAnchor::TopLeft)
        });
    }

    #[test]
    fn unknown_commands_are_reported_with_their_panel_and_entry() {
        let mut panels = UiPanels::default();
        panels.register(panel(PanelDirection::Row, PanelAnchor::TopLeft));
        let unknown = panels.entries_with_unknown_commands(|id| id == "x.a" || id == "x.c");
        assert_eq!(unknown, vec![("menu/b".to_string(), "x.b".to_string())]);
    }
}

#[cfg(test)]
mod stacking_tests {
    use super::*;

    const ONE: &[UiButtonEntry] = &[UiButtonEntry {
        id: "go",
        label: "Go",
        command_line: "x.go",
    }];

    fn panel(id: &'static str, anchor: PanelAnchor) -> UiPanel {
        UiPanel {
            id,
            title: None,
            anchor,
            direction: PanelDirection::Column,
            entries: ONE,
            visible: true,
        }
    }

    #[test]
    fn debug_panels_are_hidden_until_debug_is_shown_and_leave_no_gap() {
        let mut panels = UiPanels::default();
        panels.register(panel("a_test", PanelAnchor::TopLeft));
        panels.register(panel("b_real", PanelAnchor::TopLeft));
        let viewport = Vec2::new(1280.0, 720.0);
        let first_top = |panels: &UiPanels| {
            let layouts = panels.layouts(viewport);
            (layouts.len(), layouts[0].0, layouts[0].1.bounds.top)
        };
        let (count, id, top) = first_top(&panels);
        assert_eq!((count, id), (1, "b_real"));
        panels.set_debug_shown(true);
        let (count, id, _) = first_top(&panels);
        assert_eq!((count, id), (2, "a_test"));
        panels.set_debug_shown(false);
        assert_eq!(first_top(&panels).2, top);
    }

    #[test]
    fn panels_at_one_corner_stack_and_a_hidden_one_leaves_no_gap() {
        let mut panels = UiPanels::default();
        panels.register(panel("a_first", PanelAnchor::TopLeft));
        panels.register(panel("b_second", PanelAnchor::TopLeft));
        panels.register(panel("c_third", PanelAnchor::TopLeft));
        panels.register(panel("d_right", PanelAnchor::TopRight));
        let viewport = Vec2::new(1280.0, 720.0);
        let tops = |panels: &UiPanels| -> Vec<(&str, f32)> {
            panels
                .layouts(viewport)
                .into_iter()
                .map(|(id, layout)| (id, layout.bounds.top))
                .collect()
        };
        let step = BUTTON_HEIGHT + PANEL_GAP;
        assert_eq!(
            tops(&panels),
            vec![
                ("a_first", PANEL_MARGIN),
                ("b_second", PANEL_MARGIN + step),
                ("c_third", PANEL_MARGIN + 2.0 * step),
                ("d_right", PANEL_MARGIN),
            ]
        );
        panels.set_visible("b_second", false).unwrap();
        assert_eq!(tops(&panels)[1], ("c_third", PANEL_MARGIN + step));
        let layouts = panels.layouts(viewport);
        assert_eq!(layouts[1].1.buttons[0].rect.top, PANEL_MARGIN + step);
    }
}
