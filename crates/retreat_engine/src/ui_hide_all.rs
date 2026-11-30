//! `ui.hide_all <on|off>`: hides every UI root node (panels, HUD, windows) until turned off, so a
//! snapshot shows only the world. Added for Dungeon-Crawler's city kit gallery (2026-11-30): its
//! account module shows the login panel again every frame, so `ui.hide_panel` alone could not
//! clear the view.
//!
//! While on, every UI root (a `Node` without a parent) gets `Visibility::Hidden` each frame,
//! including roots built after the command (modules rebuild their UI when it changes); the
//! children follow their root. Off gives the roots it hid back `Visibility::Inherited`. The UI's
//! state (which panels are shown, focus) is not touched, only drawing.

use bevy::prelude::*;
use retreat_engine_api::{AppCommandExt, CommandArgs, CommandOutcome, CommandResult};

/// Whether `ui.hide_all on` is in force.
#[derive(Resource, Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct UiAllHidden(pub bool);

/// Marks a root node hidden by `ui.hide_all`, so `off` restores only those.
#[derive(Component, Debug)]
struct HiddenByUiHideAll;

pub(crate) fn register_ui_hide_all(app: &mut App) {
    app.init_resource::<UiAllHidden>()
        .add_systems(
            PostUpdate,
            apply_ui_all_hidden
                .before(bevy::camera::visibility::VisibilitySystems::VisibilityPropagate),
        )
        .register_command("ui.hide_all", "ui.hide_all <on|off>", ui_hide_all_command);
}

fn ui_hide_all_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(1)?;
    let word: String = args.parse(0, "on|off")?;
    let hidden = match word.as_str() {
        "on" => true,
        "off" => false,
        other => return Err(args.failure(format!("expected `on` or `off`, got `{other}`"))),
    };
    world.resource_mut::<UiAllHidden>().0 = hidden;
    Ok(CommandOutcome::Continue)
}

/// Every UI root node: a `Node` without a parent, with its visibility and whether we hid it.
type UiRoots<'w, 's> = Query<
    'w,
    's,
    (Entity, &'static mut Visibility, Has<HiddenByUiHideAll>),
    (With<Node>, Without<ChildOf>),
>;

fn apply_ui_all_hidden(mut commands: Commands, hidden: Res<UiAllHidden>, mut roots: UiRoots) {
    for (entity, mut visibility, marked) in &mut roots {
        if hidden.0 {
            if *visibility != Visibility::Hidden {
                *visibility = Visibility::Hidden;
            }
            if !marked {
                commands.entity(entity).insert(HiddenByUiHideAll);
            }
        } else if marked {
            *visibility = Visibility::Inherited;
            commands.entity(entity).remove::<HiddenByUiHideAll>();
        }
    }
}
