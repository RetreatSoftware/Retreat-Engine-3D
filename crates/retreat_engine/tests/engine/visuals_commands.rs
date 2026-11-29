//! Looks in an app without a window or GPU. Drawing itself is checked by the verify scripts.

use bevy::prelude::*;
use retreat_engine::{NothingDrawn, RetreatCommandsPlugin, VisualsPlugin};
use retreat_engine_api::CharacterVisual;

fn app(drawn: bool) -> App {
    let mut app = App::new();
    app.add_plugins((MinimalPlugins, AssetPlugin::default()))
        .init_asset::<Mesh>()
        .init_asset::<StandardMaterial>()
        .add_plugins(RetreatCommandsPlugin::default())
        .add_plugins(VisualsPlugin);
    if !drawn {
        app.init_resource::<NothingDrawn>();
    }
    app.world_mut().spawn((
        Name::new("hero"),
        CharacterVisual::default(),
        Transform::default(),
    ));
    app.finish();
    app.cleanup();
    app.update();
    app
}

fn has_visual(app: &mut App) -> bool {
    let mut names = app.world_mut().query::<&Name>();
    names
        .iter(app.world())
        .any(|name| name.as_str() == "hero/visual")
}

/// Crawler phase 6: an app that never draws (a server, a bot) builds no looks, so no model loads.
#[test]
fn an_app_that_never_draws_builds_no_looks() {
    assert!(has_visual(&mut app(true)), "a drawing app builds the look");
    assert!(
        !has_visual(&mut app(false)),
        "an app that never draws builds none"
    );
}
