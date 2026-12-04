//! Looks in an app without a window or GPU. Drawing itself is checked by the verify scripts.

use std::time::Duration;

use bevy::prelude::*;
use bevy::time::TimeUpdateStrategy;
use retreat_engine::{NothingDrawn, RetreatCommandsPlugin, VisualsPlugin};
use retreat_engine_api::{CharacterVisual, EntityColor, HitFlash, run_command_line};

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

/// A hit flashes the entity's parts red, then white, 0.1 s each, then gives their material back.
#[test]
fn a_hit_flash_is_red_then_white_then_the_own_material() {
    let mut app = app(true);
    app.insert_resource(TimeUpdateStrategy::ManualDuration(Duration::from_millis(
        40,
    )));
    let own = app
        .world_mut()
        .resource_mut::<Assets<StandardMaterial>>()
        .add(StandardMaterial::default());
    let rat = app
        .world_mut()
        .spawn((Name::new("rat"), EntityColor(Color::BLACK)))
        .id();
    let part = app
        .world_mut()
        .spawn((MeshMaterial3d(own), ChildOf(rat)))
        .id();
    app.update();
    let drawn = |app: &App| {
        let handle = &app
            .world()
            .get::<MeshMaterial3d<StandardMaterial>>(part)
            .expect("material")
            .0;
        app.world()
            .resource::<Assets<StandardMaterial>>()
            .get(handle)
            .expect("asset")
            .base_color
    };
    run_command_line(app.world_mut(), "visual.hit_flash rat").expect("flashes");
    let mut colors = Vec::new();
    for _ in 0..7 {
        app.update();
        colors.push(drawn(&app));
    }
    let red = Color::srgb(1.0, 0.0, 0.0);
    // 0, 40, 80 ms red; 120, 160 white; 200 on its own color again.
    assert_eq!(&colors[..3], &[red; 3]);
    assert_eq!(&colors[3..5], &[Color::linear_rgb(8.0, 8.0, 8.0); 2]);
    assert_eq!(&colors[5..], &[Color::BLACK; 2]);
    assert!(app.world().get::<HitFlash>(rat).is_none());
}
