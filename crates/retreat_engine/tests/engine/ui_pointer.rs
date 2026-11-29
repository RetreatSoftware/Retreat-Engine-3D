//! Real pointer and keyboard input on panels (regression for 2026-11-29: the user's first hand play
//! of the crawler; a real click on the login name field did not focus it, while every script
//! passed because `ui.focus_field` and `ui.press` skip Bevy's picking and click-to-focus).
//!
//! The app is the real engine (`RetreatEnginePlugin`: Bevy's picking, focus, text input and button
//! widgets as a game gets them) without a GPU, plus a `Window` + `PrimaryWindow` entity, so the
//! `input.pointer_*` and `input.type_keys` commands write the same window messages winit writes
//! for the OS mouse and keyboard.

use bevy::prelude::*;
use bevy::ui::ComputedNode;
use bevy::window::{PrimaryWindow, WindowResolution};
use retreat_engine::RetreatEnginePlugin;
use retreat_engine_api::{
    AppCommandExt, AppInputExt, AppUiExt, CommandOutcome, CursorCapture, InputAction, InputKey,
    PanelAnchor, PanelDirection, UiButtonEntry, UiPanel, UiTextField, UiTextFields,
    run_command_line,
};

/// Frames to wait for the panel to be built and laid out (fonts load in the background).
const MAX_LAYOUT_FRAMES: u32 = 300;
/// Frames after an input step: picking reads the messages on the next frame, the widget applies
/// edits in `PostUpdate`, and the focus is mirrored after that.
const FRAMES_PER_STEP: u32 = 3;

const FIELDS: &[UiTextField] = &[UiTextField {
    id: "name",
    placeholder: "Your name",
    max_chars: 16,
    submit_command: "test.login",
    clear_on_submit: false,
    empty_submit_line: Some("test.ask_for_name"),
}];

const ENTRIES: &[UiButtonEntry] = &[
    UiButtonEntry {
        id: "count",
        label: "Count",
        command_line: "test.count",
    },
    UiButtonEntry {
        id: "log_in",
        label: "Log in",
        command_line: "ui.submit_field login name",
    },
];

/// What the panel's commands saw (a resource: every test has its own app).
#[derive(Resource, Default)]
struct Counts {
    pressed: usize,
    asked_for_name: usize,
    logins: Vec<String>,
}

fn pointer_app() -> App {
    let mut app = App::new();
    app.add_plugins(RetreatEnginePlugin {
        headless: true,
        no_render: true,
        // No log subscriber of its own (tests share one process) and no sound device.
        bot: true,
        ..RetreatEnginePlugin::new("ui pointer test")
    })
    .init_resource::<Counts>()
    .register_command("test.count", "test.count", |world, _args| {
        world.resource_mut::<Counts>().pressed += 1;
        Ok(CommandOutcome::Continue)
    })
    .register_command("test.ask_for_name", "test.ask_for_name", |world, _args| {
        world.resource_mut::<Counts>().asked_for_name += 1;
        Ok(CommandOutcome::Continue)
    })
    .register_command("test.login", "test.login <name>", |world, args| {
        let name: String = args.parse(0, "name")?;
        world.resource_mut::<Counts>().logins.push(name);
        Ok(CommandOutcome::Continue)
    })
    // A game's mouse action, as the crawler's movement module binds one (capture on click).
    .register_action(InputAction {
        id: "test_capture",
        command_line: "input.capture_cursor",
        default_keys: &[InputKey::MouseLeft],
    })
    .register_panel(UiPanel {
        id: "login",
        title: Some("Log in"),
        anchor: PanelAnchor::Center,
        direction: PanelDirection::Column,
        entries: ENTRIES,
        visible: true,
    })
    .register_text_fields("login", FIELDS);
    // The primary window a winit app has (no OS window behind it here).
    app.world_mut().spawn((
        Window {
            resolution: WindowResolution::new(1280, 720),
            ..default()
        },
        PrimaryWindow,
    ));
    app.world_mut().spawn(Camera3d::default());
    app.finish();
    app.cleanup();
    for _ in 0..MAX_LAYOUT_FRAMES {
        app.update();
        if is_laid_out(&mut app, "ui/login/name") && is_laid_out(&mut app, "ui/login/log_in") {
            return app;
        }
    }
    panic!("the login panel was not laid out within {MAX_LAYOUT_FRAMES} frames");
}

fn is_laid_out(app: &mut App, name: &str) -> bool {
    let world = app.world_mut();
    let mut nodes = world.query::<(&Name, &ComputedNode)>();
    nodes
        .iter(world)
        .any(|(found, node)| found.as_str() == name && node.size().min_element() > 0.0)
}

/// Runs one command line, then lets the frames pass that the input needs.
fn step(app: &mut App, line: &str) {
    if let Err(error) = run_command_line(app.world_mut(), line) {
        panic!("`{line}` failed: {error}");
    }
    for _ in 0..FRAMES_PER_STEP {
        app.update();
    }
}

fn click(app: &mut App, target: &str) {
    step(app, &format!("input.pointer_move_to {target}"));
    step(app, "input.pointer_press");
    step(app, "input.pointer_release");
}

fn click_at(app: &mut App, x: f32, y: f32) {
    step(app, &format!("input.pointer_move {x} {y}"));
    step(app, "input.pointer_press");
    step(app, "input.pointer_release");
}

fn focused(app: &App) -> Option<(&'static str, &'static str)> {
    app.world().resource::<UiTextFields>().focused
}

fn cursor_wanted(app: &App) -> bool {
    app.world().resource::<CursorCapture>().wanted
}

#[test]
fn a_real_click_on_a_field_focuses_it_and_real_keys_type_into_it() {
    let mut app = pointer_app();
    assert_eq!(focused(&app), None);
    click(&mut app, "ui/login/name");
    assert_eq!(
        focused(&app),
        Some(("login", "name")),
        "a real click on the field must give it the keyboard focus"
    );
    assert!(
        !cursor_wanted(&app),
        "a click on a field must not run the game's mouse action"
    );
    step(&mut app, "input.type_keys Ada");
    assert_eq!(
        app.world().resource::<UiTextFields>().text("login", "name"),
        "Ada"
    );
    assert_eq!(focused(&app), Some(("login", "name")));
    // Typed `a`/`d` reached the field, not the game: nothing was captured or counted.
    assert!(!cursor_wanted(&app));
}

#[test]
fn a_real_click_on_a_button_label_runs_its_entry_and_not_the_mouse_action() {
    let mut app = pointer_app();
    // The button's center is on its label, the topmost node there.
    click(&mut app, "ui/login/count");
    assert_eq!(app.world().resource::<Counts>().pressed, 1);
    assert!(
        !cursor_wanted(&app),
        "a click on a button label must not also capture the cursor"
    );
}

#[test]
fn log_in_with_an_empty_field_runs_the_fields_empty_line_and_with_a_name_logs_in() {
    let mut app = pointer_app();
    click(&mut app, "ui/login/log_in");
    let counts = app.world().resource::<Counts>();
    assert_eq!(
        counts.asked_for_name, 1,
        "an empty field must say why nothing happens"
    );
    assert!(counts.logins.is_empty());
    click(&mut app, "ui/login/name");
    step(&mut app, "input.type_keys Bob");
    click(&mut app, "ui/login/log_in");
    let counts = app.world().resource::<Counts>();
    assert_eq!(counts.logins, vec!["Bob".to_string()]);
    assert_eq!(counts.asked_for_name, 1);
}

#[test]
fn a_real_enter_on_the_field_submits_it_and_on_an_empty_field_runs_its_empty_line() {
    let mut app = pointer_app();
    click(&mut app, "ui/login/name");
    step(&mut app, "input.press_key Enter");
    let counts = app.world().resource::<Counts>();
    assert_eq!(counts.asked_for_name, 1, "Enter on an empty field says why");
    assert!(counts.logins.is_empty());
    assert_eq!(focused(&app), None, "Enter releases the field");
    click(&mut app, "ui/login/name");
    step(&mut app, "input.type_keys Cy");
    step(&mut app, "input.press_key Enter");
    let counts = app.world().resource::<Counts>();
    assert_eq!(counts.logins, vec!["Cy".to_string()]);
    assert_eq!(counts.asked_for_name, 1);
    assert_eq!(focused(&app), None);
}

#[test]
fn a_real_click_on_empty_space_runs_the_mouse_action_and_leaves_the_field() {
    let mut app = pointer_app();
    click_at(&mut app, 5.0, 5.0);
    assert!(
        cursor_wanted(&app),
        "a click on the scene reaches the game's mouse action (the real mouse path works)"
    );
    step(&mut app, "input.release_cursor");
    click(&mut app, "ui/login/name");
    assert_eq!(focused(&app), Some(("login", "name")));
    // While a field has the focus a click elsewhere only releases it (keys and clicks belong to
    // the field until then); the next click is the game's again.
    click_at(&mut app, 5.0, 5.0);
    assert_eq!(focused(&app), None, "a click elsewhere releases the field");
    assert!(!cursor_wanted(&app));
}

#[test]
fn pointer_commands_say_why_they_cannot_run() {
    let mut app = pointer_app();
    let error = run_command_line(app.world_mut(), "input.pointer_press")
        .expect_err("no move yet")
        .to_string();
    assert!(error.contains("has not moved yet"), "{error}");
    let error = run_command_line(app.world_mut(), "input.pointer_press thumb")
        .expect_err("bad button")
        .to_string();
    assert!(error.contains("left, right or middle"), "{error}");
    let error = run_command_line(app.world_mut(), "input.type_keys a-b")
        .expect_err("bad character")
        .to_string();
    assert!(error.contains("`-`"), "{error}");
    let error = run_command_line(app.world_mut(), "input.pointer_move_to ui/login/nope")
        .expect_err("no such node")
        .to_string();
    assert!(error.contains("no entity is named"), "{error}");
}
