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

#[test]
fn a_disc_is_a_level_child_that_follows_its_numbers_and_goes_with_the_component() {
    let mut app = app(true);
    run_command_line(app.world_mut(), "visual.spawn_prop warn 1 0.03 2").expect("prop");
    run_command_line(app.world_mut(), "visual.set_disc warn 2.5 0 1 0.4 0.1 0.3").expect("disc");
    app.update();
    let child = |app: &mut App| {
        let mut query = app.world_mut().query::<(Entity, &Name, &Transform)>();
        query
            .iter(app.world())
            .find(|(_, name, _)| name.as_str() == "warn/disc")
            .map(|(entity, _, transform)| (entity, *transform))
    };
    let (_, transform) = child(&mut app).expect("the disc child");
    assert!((transform.scale.x - 2.5).abs() < 1e-5, "{transform:?}");
    assert!(
        (transform.rotation * Vec3::Z).dot(Vec3::Y) > 0.999,
        "the circle's face points up: {transform:?}"
    );
    run_command_line(app.world_mut(), "assert.disc warn shown 2.5").expect("shown");
    assert!(run_command_line(app.world_mut(), "assert.disc warn shown 1.0").is_err());
    // A ring keeps scale 1 (its own annulus mesh) and a bad ring is refused.
    run_command_line(
        app.world_mut(),
        "visual.set_disc warn 2.5 2.4 1 0.4 0.1 0.8",
    )
    .expect("ring");
    app.update();
    let (_, ring) = child(&mut app).expect("still one child");
    assert!((ring.scale.x - 1.0).abs() < 1e-5);
    assert!(run_command_line(app.world_mut(), "visual.set_disc warn 2.5 3 1 1 1 1").is_err());
    let owner = retreat_engine_api_entity(&mut app, "warn");
    app.world_mut()
        .entity_mut(owner)
        .remove::<retreat_engine_api::DiscVisual>();
    app.update();
    app.update();
    assert!(
        child(&mut app).is_none(),
        "the disc went with its component"
    );
    run_command_line(app.world_mut(), "assert.disc warn gone").expect("gone");
}

fn retreat_engine_api_entity(app: &mut App, wanted: &str) -> Entity {
    let mut query = app.world_mut().query::<(Entity, &Name)>();
    query
        .iter(app.world())
        .find(|(_, name)| name.as_str() == wanted)
        .map(|(entity, _)| entity)
        .expect("named entity")
}

#[test]
fn a_material_glow_scales_only_the_named_material_and_gives_it_back() {
    use bevy::gltf::GltfMaterialName;
    let mut app = app(true);
    let crystal = app
        .world_mut()
        .resource_mut::<Assets<StandardMaterial>>()
        .add(StandardMaterial {
            emissive: LinearRgba::rgb(0.2, 0.4, 0.4),
            ..default()
        });
    let stone = app
        .world_mut()
        .resource_mut::<Assets<StandardMaterial>>()
        .add(StandardMaterial::default());
    let crawler = app.world_mut().spawn(Name::new("crawler")).id();
    let lit = app
        .world_mut()
        .spawn((
            MeshMaterial3d(crystal.clone()),
            GltfMaterialName("monsters_glow_crystal".into()),
            ChildOf(crawler),
        ))
        .id();
    let plain = app
        .world_mut()
        .spawn((
            MeshMaterial3d(stone.clone()),
            GltfMaterialName("monsters_stone".into()),
            ChildOf(crawler),
        ))
        .id();
    assert!(
        run_command_line(
            app.world_mut(),
            "assert.material_glow crawler monsters_glow_crystal 0 9"
        )
        .is_err(),
        "nothing glows before the component"
    );
    run_command_line(
        app.world_mut(),
        "visual.material_glow crawler monsters_glow_crystal 3",
    )
    .expect("glow");
    app.update();
    let emissive = |app: &App, part: Entity| {
        let handle = &app
            .world()
            .get::<MeshMaterial3d<StandardMaterial>>(part)
            .expect("material")
            .0;
        app.world()
            .resource::<Assets<StandardMaterial>>()
            .get(handle)
            .expect("asset")
            .emissive
    };
    assert_eq!(emissive(&app, lit), LinearRgba::rgb(0.6, 1.2, 1.2));
    assert_eq!(
        app.world()
            .get::<MeshMaterial3d<StandardMaterial>>(plain)
            .unwrap()
            .0,
        stone,
        "an unnamed material is untouched"
    );
    run_command_line(
        app.world_mut(),
        "assert.material_glow crawler monsters_glow_crystal 2.9 3.1",
    )
    .expect("asserted");
    run_command_line(
        app.world_mut(),
        "visual.material_glow crawler monsters_glow_crystal 0",
    )
    .expect("dark");
    app.update();
    assert_eq!(emissive(&app, lit), LinearRgba::rgb(0.0, 0.0, 0.0));
    // (alpha stays the material's own)
    // The shared material asset itself never changed.
    let shared = app
        .world()
        .resource::<Assets<StandardMaterial>>()
        .get(&crystal)
        .unwrap()
        .emissive;
    assert_eq!(shared, LinearRgba::rgb(0.2, 0.4, 0.4));
    app.world_mut()
        .entity_mut(crawler)
        .remove::<retreat_engine_api::MaterialGlow>();
    app.update();
    assert_eq!(
        app.world()
            .get::<MeshMaterial3d<StandardMaterial>>(lit)
            .unwrap()
            .0,
        crystal,
        "the original material is back"
    );
}
