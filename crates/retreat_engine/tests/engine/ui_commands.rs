//! UI toolkit commands in an app without a window or GPU: showing and hiding panels and entries,
//! errors, and the startup check. Drawing and clicking are checked by `scripts/verify/toolbar.cmds`
//! and `scripts/verify/module_menu.cmds` (they need a camera and rendering for the pictures).

use bevy::prelude::*;
use retreat_engine::{CommandScript, RetreatCommandsPlugin, UiHudPlugin, UiPanelsPlugin};
use retreat_engine_api::{
    AppCommandExt, AppHudExt, AppUiExt, CommandOutcome, HudAnchor, HudKind, HudWidget, PanelAnchor,
    PanelDirection, UiButtonEntry, UiPanel, UiPanels,
};

const MAX_UPDATES: u32 = 200;

const ENTRIES: &[UiButtonEntry] = &[
    UiButtonEntry {
        id: "one",
        label: "One",
        command_line: "test.noop",
    },
    UiButtonEntry {
        id: "two",
        label: "Two",
        command_line: "test.noop",
    },
];

fn panel() -> UiPanel {
    UiPanel {
        id: "menu",
        title: Some("Menu"),
        anchor: PanelAnchor::Center,
        direction: PanelDirection::Column,
        entries: ENTRIES,
        visible: false,
    }
}

fn run_script(text: &str) -> (App, Option<String>) {
    let mut app = App::new();
    app.add_plugins(MinimalPlugins)
        .add_plugins(RetreatCommandsPlugin {
            seed: 0,
            command_script: Some(CommandScript::from_text("test.cmds", text)),
        })
        .add_plugins((UiPanelsPlugin, UiHudPlugin))
        .register_command("test.noop", "test.noop", |_world, _args| {
            Ok(CommandOutcome::Continue)
        })
        .register_panel(panel())
        .register_hud_widget(HudWidget {
            id: "status",
            anchor: HudAnchor::TopLeft,
            kind: HudKind::Text { font_size: 20.0 },
            visible: true,
        });
    app.finish();
    app.cleanup();
    for _ in 0..MAX_UPDATES {
        app.update();
        if app.should_exit().is_some() {
            break;
        }
    }
    let failure = app
        .world()
        .resource::<CommandScript>()
        .failure()
        .map(String::from);
    (app, failure)
}

fn failure_of(text: &str) -> String {
    run_script(text).1.expect("the script must fail")
}

#[test]
fn show_and_hide_change_the_panel_and_its_entries() {
    let (app, failure) = run_script(
        "ui.show_panel menu\nui.hide_entry menu one\nui.hide_entry menu one\nui.list\nquit\n",
    );
    assert_eq!(failure, None);
    let panels = app.world().resource::<UiPanels>();
    assert!(panels.is_visible("menu"));
    let shown: Vec<&str> = panels
        .visible_entries("menu")
        .iter()
        .map(|entry| entry.id)
        .collect();
    assert_eq!(shown, ["two"]);

    let (app, failure) = run_script(
        "ui.show_panel menu\nui.hide_entry menu one\nui.show_entry menu one\nui.hide_panel menu\nquit\n",
    );
    assert_eq!(failure, None);
    let panels = app.world().resource::<UiPanels>();
    assert!(!panels.is_visible("menu"));
    assert_eq!(panels.visible_entries("menu").len(), 2);
}

#[test]
fn errors_name_the_command_the_bad_value_and_the_choices() {
    let failure = failure_of("ui.show_panel menue\nquit\n");
    assert!(
        failure.contains("no panel `menue`; panels: menu"),
        "{failure}"
    );
    let failure = failure_of("ui.hide_entry menu three\nquit\n");
    assert!(
        failure.contains("panel `menu` has no entry `three`; entries: one, two"),
        "{failure}"
    );
    let failure = failure_of("ui.show_panel\nquit\n");
    assert!(
        failure.contains("usage: ui.show_panel <panel>"),
        "{failure}"
    );
}

#[test]
fn pressing_a_button_that_is_not_shown_says_why() {
    let failure = failure_of("ui.press menu one\nquit\n");
    assert!(
        failure.contains("button `one` of panel `menu` is not shown"),
        "{failure}"
    );
    let failure = failure_of("ui.press menu nine\nquit\n");
    assert!(failure.contains("has no entry `nine`"), "{failure}");
}

#[test]
#[should_panic(expected = "UI panel entry `menu/one` runs command `test.noop`")]
fn a_panel_entry_with_an_unregistered_command_panics_at_startup() {
    let mut app = App::new();
    app.add_plugins(MinimalPlugins)
        .add_plugins(RetreatCommandsPlugin::default())
        .add_plugins((UiPanelsPlugin, UiHudPlugin))
        .register_panel(panel())
        .register_hud_widget(HudWidget {
            id: "status",
            anchor: HudAnchor::TopLeft,
            kind: HudKind::Text { font_size: 20.0 },
            visible: true,
        });
    app.finish();
}

#[test]
fn a_widget_text_is_set_asserted_and_hidden_by_command() {
    let (_, failure) =
        run_script("ui.set_text status round 2 of 3\nassert.ui_text status round 2 of 3\nquit\n");
    assert_eq!(failure, None);
    let hidden = failure_of("ui.hide_widget status\nassert.ui_text status\nquit\n");
    assert!(hidden.contains("is hidden"), "{hidden}");
    let unknown = failure_of("ui.set_text nope x\nquit\n");
    assert!(unknown.contains("status"), "lists the widgets: {unknown}");
}

#[test]
fn a_panels_state_is_asserted_without_rendering() {
    let (_, failure) = run_script(
        "assert.ui_panel_state menu hidden\nui.show_panel menu\nassert.ui_panel_state menu shown\nquit\n",
    );
    assert_eq!(failure, None);
    let failure = failure_of("assert.ui_panel_state menu shown\n");
    assert!(failure.contains("panel `menu` is hidden"), "{failure}");
    let failure = failure_of("assert.ui_panel_state nothing shown\n");
    assert!(failure.contains("there is no panel `nothing`"), "{failure}");
}

/// Crawler phase 6: without drawing (a bot, `NothingDrawn`) `ui.press` runs a shown entry's
/// command line, and refuses a hidden one, as a click on the drawn button would.
#[test]
fn without_drawing_a_press_runs_a_shown_entry_and_refuses_a_hidden_one() {
    use std::sync::{Arc, Mutex};
    let pressed = Arc::new(Mutex::new(0));
    let count = pressed.clone();
    let mut app = App::new();
    app.add_plugins(MinimalPlugins)
        .add_plugins(RetreatCommandsPlugin {
            seed: 0,
            command_script: Some(CommandScript::from_text(
                "test.cmds",
                "ui.show_panel menu\nui.press menu one\nwait 2\nui.hide_entry menu one\nui.press menu one\n",
            )),
        })
        .add_plugins(UiPanelsPlugin)
        .init_resource::<retreat_engine::NothingDrawn>()
        .register_command("test.count", "test.count", move |_world, _args| {
            *count.lock().unwrap() += 1;
            Ok(CommandOutcome::Continue)
        })
        .register_panel(UiPanel {
            entries: &[UiButtonEntry {
                id: "one",
                label: "One",
                command_line: "test.count",
            }],
            ..panel()
        });
    app.finish();
    app.cleanup();
    let mut failures = Vec::new();
    for _ in 0..MAX_UPDATES {
        app.update();
        if let Some(failure) = app.world().resource::<CommandScript>().failure() {
            failures.push(failure.to_string());
            break;
        }
    }
    // The shown entry ran once; the press after hiding it fails (line 5).
    assert_eq!(*pressed.lock().unwrap(), 1);
    assert_eq!(failures.len(), 1);
    assert!(
        failures[0].contains("test.cmds:5") && failures[0].contains("not shown"),
        "{:?}",
        failures
    );
}

/// `ui.hide_all on` hides every UI root (also one built after the command, as a module rebuilding
/// its panel does) and leaves children to follow their root; `off` shows exactly those again.
/// Added for Dungeon-Crawler's city kit gallery (its login panel is shown again every frame).
#[test]
fn hide_all_hides_every_ui_root_until_turned_off() {
    #[derive(Component)]
    struct TestRoot;
    #[derive(Component)]
    struct TestChild;

    fn expect_roots(world: &mut World, wanted: Visibility) -> Result<(), String> {
        let mut roots = world.query_filtered::<&Visibility, With<TestRoot>>();
        let found: Vec<Visibility> = roots.iter(world).copied().collect();
        if found.len() != 2 || found.iter().any(|v| *v != wanted) {
            return Err(format!("roots are {found:?}, expected two {wanted:?}"));
        }
        let mut children = world.query_filtered::<&Visibility, With<TestChild>>();
        let child = *children.single(world).map_err(|e| e.to_string())?;
        if child != Visibility::Inherited {
            return Err(format!("the child was changed to {child:?}"));
        }
        Ok(())
    }

    let mut app = App::new();
    app.add_plugins(MinimalPlugins)
        .add_plugins(RetreatCommandsPlugin {
            seed: 0,
            command_script: Some(CommandScript::from_text(
                "test.cmds",
                "test.spawn_root\nui.hide_all on\nwait 2\ntest.spawn_root_alone\nwait 2\ntest.roots_hidden\nui.hide_all off\nwait 2\ntest.roots_shown\nquit\n",
            )),
        })
        .add_plugins((UiPanelsPlugin, UiHudPlugin))
        .register_command("test.spawn_root", "test.spawn_root", |world, _args| {
            world.spawn((Node::default(), TestRoot)).with_child((Node::default(), TestChild));
            Ok(CommandOutcome::Continue)
        })
        .register_command("test.spawn_root_alone", "test.spawn_root_alone", |world, _args| {
            world.spawn((Node::default(), TestRoot));
            Ok(CommandOutcome::Continue)
        })
        .register_command("test.roots_hidden", "test.roots_hidden", |world, args| {
            expect_roots(world, Visibility::Hidden).map_err(|m| args.failure(m))?;
            Ok(CommandOutcome::Continue)
        })
        .register_command("test.roots_shown", "test.roots_shown", |world, args| {
            expect_roots(world, Visibility::Inherited).map_err(|m| args.failure(m))?;
            Ok(CommandOutcome::Continue)
        });
    app.finish();
    app.cleanup();
    for _ in 0..MAX_UPDATES {
        app.update();
        if app.should_exit().is_some() {
            break;
        }
    }
    let failure = app
        .world()
        .resource::<CommandScript>()
        .failure()
        .map(String::from);
    assert_eq!(failure, None);
    let bad = failure_of("ui.hide_all maybe\nquit\n");
    assert!(bad.contains("expected `on` or `off`"), "{bad}");
}

/// Debug panels (ids ending in `_test`) are hidden at the start and `ui.toggle_debug` (key F1)
/// shows and hides them.
#[test]
fn toggle_debug_shows_and_hides_debug_panels() {
    let (app, failure) = run_script(
        "assert.ui_debug hidden\nui.toggle_debug\nassert.ui_debug shown\nui.toggle_debug\nassert.ui_debug hidden\nquit\n",
    );
    assert_eq!(failure, None);
    assert!(!app.world().resource::<UiPanels>().debug_shown());
    let bad = failure_of("assert.ui_debug shown\nquit\n");
    assert!(bad.contains("debug panels are hidden"), "{bad}");
}
