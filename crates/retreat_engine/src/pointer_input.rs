//! Real window input for scripts (decided 2026-11-29, found when the user first played the crawler
//! by hand: a real click on the login name field did not focus it, while every script passed,
//! because scripts used `ui.focus_field` / `ui.press`, which skip Bevy's picking and focus).
//!
//! These commands write the same window messages winit writes for the OS mouse and keyboard
//! (`WindowEvent::CursorMoved` + `CursorMoved`, `WindowEvent::MouseButtonInput` +
//! `MouseButtonInput`, `WindowEvent::KeyboardInput` + `KeyboardInput`) for the primary window, so
//! everything after the OS runs as for a player: Bevy picking (hover, press, click), Bevy's
//! click-to-focus, the text widget's typing, `ButtonInput<MouseButton>` and the input actions.
//! The messages are read on the next frame, so a script gives each step its own line.
//!
//! They need a primary window: a windowed run (`--commands` without `--headless`), or a test that
//! spawns a `Window` + `PrimaryWindow` entity. Headless runs draw to an image, which the mouse
//! pointer can never be over, so the commands fail there with that reason.
//!
//! Limits: the OS cursor is not moved and `Window::cursor_position` is not set (setting it would
//! make winit warp the player's real cursor); item-grid hovering reads that, so grids are not
//! driven by these commands. Typed text is letters, digits and spaces.
//!
//! Commands: `input.pointer_move <x> <y>` (logical pixels from the window's top-left corner),
//! `input.pointer_move_to <entity name>` (the center of a drawn UI node, e.g. `ui/account_login/name`),
//! `input.pointer_press [left|right|middle]`, `input.pointer_release [left|right|middle]`,
//! `input.type_keys <text...>`, `input.press_key <Enter|Escape|Backspace|Tab>`.

use bevy::input::ButtonState;
use bevy::input::keyboard::{Key, KeyCode, KeyboardInput};
use bevy::input::mouse::MouseButtonInput;
use bevy::prelude::*;
use bevy::ui::{ComputedNode, UiGlobalTransform};
use bevy::window::{CursorMoved, PrimaryWindow, WindowEvent};
use retreat_engine_api::{AppCommandExt, CommandArgs, CommandError, CommandOutcome, CommandResult};

use crate::entity_names::find_unique_entity_by_name;

/// Adds the real window input commands (part of `InputActionsPlugin`).
pub(crate) fn add_pointer_input(app: &mut App) {
    app.init_resource::<ScriptPointer>()
        .register_command(
            "input.pointer_move",
            "input.pointer_move <x> <y>",
            pointer_move_command,
        )
        .register_command(
            "input.pointer_move_to",
            "input.pointer_move_to <entity name>",
            pointer_move_to_command,
        )
        .register_command(
            "input.pointer_press",
            "input.pointer_press [left|right|middle]",
            pointer_press_command,
        )
        .register_command(
            "input.pointer_release",
            "input.pointer_release [left|right|middle]",
            pointer_release_command,
        )
        .register_command(
            "input.type_keys",
            "input.type_keys <text...>",
            type_keys_command,
        )
        .register_command(
            "input.press_key",
            "input.press_key <Enter|Escape|Backspace|Tab>",
            press_key_command,
        );
}

/// Where the scripted pointer last moved, in logical window pixels (for the `delta` winit sends).
#[derive(Resource, Default)]
struct ScriptPointer(Option<Vec2>);

/// The primary window, or an error saying why there is none.
fn primary_window(world: &mut World, args: &CommandArgs) -> Result<Entity, CommandError> {
    let mut windows = world.query_filtered::<Entity, With<PrimaryWindow>>();
    windows.iter(world).next().ok_or_else(|| {
        args.failure(
            "there is no primary window, so a real pointer or key cannot reach the game; run \
             the script in a window (without --headless)",
        )
    })
}

/// Writes one cursor move to `position` (logical pixels), as winit does.
fn move_pointer(world: &mut World, window: Entity, position: Vec2) {
    let delta = world
        .resource::<ScriptPointer>()
        .0
        .map(|last| position - last);
    world.resource_mut::<ScriptPointer>().0 = Some(position);
    let moved = CursorMoved {
        window,
        position,
        delta,
    };
    world.write_message(WindowEvent::from(moved.clone()));
    world.write_message(moved);
}

/// `input.pointer_move <x> <y>`.
fn pointer_move_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(2)?;
    let x: f32 = args.parse(0, "x")?;
    let y: f32 = args.parse(1, "y")?;
    let window = primary_window(world, args)?;
    move_pointer(world, window, Vec2::new(x, y));
    Ok(CommandOutcome::Continue)
}

/// `input.pointer_move_to <entity name>`: moves to the center of a drawn UI node.
fn pointer_move_to_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "entity name")?;
    let window = primary_window(world, args)?;
    let entity = find_unique_entity_by_name(world, args, &name)?;
    let (Some(node), Some(transform)) = (
        world.get::<ComputedNode>(entity),
        world.get::<UiGlobalTransform>(entity),
    ) else {
        return Err(args.failure(format!("`{name}` is not a UI node")));
    };
    if node.size() == Vec2::ZERO {
        return Err(args.failure(format!(
            "UI node `{name}` has no size yet (not laid out, or hidden)"
        )));
    }
    // UI nodes are placed in physical pixels; the pointer moves in logical ones.
    let center = transform.translation * node.inverse_scale_factor();
    move_pointer(world, window, center);
    Ok(CommandOutcome::Continue)
}

/// The mouse button an optional argument names (default left).
fn parse_button(args: &CommandArgs) -> Result<MouseButton, CommandError> {
    if args.rest(0).len() > 1 {
        return Err(args.failure("expected at most one button: left, right or middle"));
    }
    match args.rest(0).first().map(String::as_str) {
        None | Some("left") => Ok(MouseButton::Left),
        Some("right") => Ok(MouseButton::Right),
        Some("middle") => Ok(MouseButton::Middle),
        Some(other) => Err(args.failure(format!(
            "`{other}` is not a mouse button; use left, right or middle"
        ))),
    }
}

fn write_button(world: &mut World, args: &CommandArgs, state: ButtonState) -> CommandResult {
    let button = parse_button(args)?;
    let window = primary_window(world, args)?;
    if world.resource::<ScriptPointer>().0.is_none() {
        return Err(args.failure(
            "the pointer has not moved yet, so it is over nothing; use input.pointer_move or \
             input.pointer_move_to first",
        ));
    }
    let input = MouseButtonInput {
        button,
        state,
        window,
    };
    world.write_message(WindowEvent::from(input));
    world.write_message(input);
    Ok(CommandOutcome::Continue)
}

/// `input.pointer_press [left|right|middle]`: the button goes down where the pointer is.
fn pointer_press_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    write_button(world, args, ButtonState::Pressed)
}

/// `input.pointer_release [left|right|middle]`: the button comes up (a press and release on one
/// button is a click).
fn pointer_release_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    write_button(world, args, ButtonState::Released)
}

/// The physical key and the logical key of a character a script types. Pure.
pub(crate) fn key_for_character(character: char) -> Option<(KeyCode, Key)> {
    const LETTERS: [KeyCode; 26] = [
        KeyCode::KeyA,
        KeyCode::KeyB,
        KeyCode::KeyC,
        KeyCode::KeyD,
        KeyCode::KeyE,
        KeyCode::KeyF,
        KeyCode::KeyG,
        KeyCode::KeyH,
        KeyCode::KeyI,
        KeyCode::KeyJ,
        KeyCode::KeyK,
        KeyCode::KeyL,
        KeyCode::KeyM,
        KeyCode::KeyN,
        KeyCode::KeyO,
        KeyCode::KeyP,
        KeyCode::KeyQ,
        KeyCode::KeyR,
        KeyCode::KeyS,
        KeyCode::KeyT,
        KeyCode::KeyU,
        KeyCode::KeyV,
        KeyCode::KeyW,
        KeyCode::KeyX,
        KeyCode::KeyY,
        KeyCode::KeyZ,
    ];
    const DIGITS: [KeyCode; 10] = [
        KeyCode::Digit0,
        KeyCode::Digit1,
        KeyCode::Digit2,
        KeyCode::Digit3,
        KeyCode::Digit4,
        KeyCode::Digit5,
        KeyCode::Digit6,
        KeyCode::Digit7,
        KeyCode::Digit8,
        KeyCode::Digit9,
    ];
    let code = if character == ' ' {
        return Some((KeyCode::Space, Key::Space));
    } else if character.is_ascii_alphabetic() {
        LETTERS[(character.to_ascii_lowercase() as u8 - b'a') as usize]
    } else if character.is_ascii_digit() {
        DIGITS[(character as u8 - b'0') as usize]
    } else {
        return None;
    };
    Some((code, Key::Character(character.to_string().into())))
}

/// `input.type_keys <text...>`: presses and releases one key per character, as a keyboard does
/// (whatever has the keyboard focus receives them; keys bound to input actions go down too).
fn type_keys_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    let text = args.rest(0).join(" ");
    if text.is_empty() {
        return Err(args.failure("nothing to type; give the text after the command"));
    }
    let window = primary_window(world, args)?;
    let mut keys = Vec::new();
    for character in text.chars() {
        let Some(key) = key_for_character(character) else {
            return Err(args.failure(format!(
                "`{character}` cannot be typed by a script; use letters, digits and spaces"
            )));
        };
        keys.push((character, key));
    }
    for (character, (key_code, logical_key)) in keys {
        write_key_press(
            world,
            window,
            key_code,
            logical_key,
            Some(character.to_string()),
        );
    }
    Ok(CommandOutcome::Continue)
}

/// Writes one key going down then up, as winit does (`text` only on the press).
fn write_key_press(
    world: &mut World,
    window: Entity,
    key_code: KeyCode,
    logical_key: Key,
    text: Option<String>,
) {
    for state in [ButtonState::Pressed, ButtonState::Released] {
        let input = KeyboardInput {
            key_code,
            logical_key: logical_key.clone(),
            state,
            text: if state.is_pressed() {
                text.as_deref().map(Into::into)
            } else {
                None
            },
            repeat: false,
            window,
        };
        world.write_message(WindowEvent::from(input.clone()));
        world.write_message(input);
    }
}

/// The keys `input.press_key` knows: name, physical key, logical key, the text winit sends. Pure.
pub(crate) fn named_key(name: &str) -> Option<(KeyCode, Key, Option<&'static str>)> {
    match name {
        "Enter" => Some((KeyCode::Enter, Key::Enter, Some("\r"))),
        "Escape" => Some((KeyCode::Escape, Key::Escape, None)),
        "Backspace" => Some((KeyCode::Backspace, Key::Backspace, None)),
        "Tab" => Some((KeyCode::Tab, Key::Tab, Some("\t"))),
        _ => None,
    }
}

/// `input.press_key <Enter|Escape|Backspace|Tab>`: presses and releases one named key, as a
/// keyboard does (Enter on a focused text field submits it).
fn press_key_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let name: String = args.parse(0, "key")?;
    let Some((key_code, logical_key, text)) = named_key(&name) else {
        return Err(args.failure(format!(
            "`{name}` is not a key input.press_key knows; use Enter, Escape, Backspace or Tab              (letters and digits: input.type_keys)"
        )));
    };
    let window = primary_window(world, args)?;
    write_key_press(world, window, key_code, logical_key, text.map(String::from));
    Ok(CommandOutcome::Continue)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn letters_digits_and_space_have_keys_and_other_characters_do_not() {
        assert_eq!(
            key_for_character('a'),
            Some((KeyCode::KeyA, Key::Character("a".into())))
        );
        assert_eq!(
            key_for_character('Z'),
            Some((KeyCode::KeyZ, Key::Character("Z".into())))
        );
        assert_eq!(
            key_for_character('7'),
            Some((KeyCode::Digit7, Key::Character("7".into())))
        );
        assert_eq!(key_for_character(' '), Some((KeyCode::Space, Key::Space)));
        assert_eq!(key_for_character('-'), None);
        assert_eq!(key_for_character('é'), None);
    }
}
