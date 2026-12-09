//! Looks in an app without a window or GPU. Drawing itself is checked by the verify scripts.

use std::time::Duration;

use bevy::prelude::*;
use bevy::time::TimeUpdateStrategy;
use retreat_engine::{NothingDrawn, RetreatCommandsPlugin, VisualsPlugin};
use retreat_engine_api::{CharacterVisual, EntityColor, HideVisuals, HitFlash, run_command_line};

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

/// Scaling plan S2: taking `CharacterVisual` off an entity removes its visual child (so its model
/// can be freed); putting it back builds a new one.
#[test]
fn a_removed_character_visual_takes_its_child_with_it() {
    let mut app = app(true);
    assert!(has_visual(&mut app));
    let hero = app
        .world_mut()
        .query::<(Entity, &Name)>()
        .iter(app.world())
        .find(|(_, name)| name.as_str() == "hero")
        .map(|(entity, _)| entity)
        .expect("the hero exists");
    app.world_mut().entity_mut(hero).remove::<CharacterVisual>();
    app.update();
    assert!(!has_visual(&mut app), "the visual child is gone");
    app.world_mut()
        .entity_mut(hero)
        .insert(CharacterVisual::default());
    app.update();
    assert!(has_visual(&mut app), "a new visual is built");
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

#[test]
fn a_ground_rect_is_a_level_child_scaled_to_its_size_and_goes_with_the_component() {
    let mut app = app(true);
    run_command_line(app.world_mut(), "visual.spawn_prop slam 1 0.03 2").expect("prop");
    run_command_line(
        app.world_mut(),
        "visual.set_ground_rect slam 3 4.5 0.2 0.8 1 0.3",
    )
    .expect("rect");
    app.update();
    let child = |app: &mut App| {
        let mut query = app.world_mut().query::<(Entity, &Name, &Transform)>();
        query
            .iter(app.world())
            .find(|(_, name, _)| name.as_str() == "slam/rect")
            .map(|(entity, _, transform)| (entity, *transform))
    };
    let (_, transform) = child(&mut app).expect("the rect child");
    assert!((transform.scale.x - 3.0).abs() < 1e-5, "{transform:?}");
    assert!((transform.scale.y - 4.5).abs() < 1e-5, "{transform:?}");
    assert!(
        (transform.rotation * Vec3::Z).dot(Vec3::Y) > 0.999,
        "the face points up: {transform:?}"
    );
    // The length (the square's Y) runs along the owner's Z.
    assert!((transform.rotation * Vec3::Y).dot(Vec3::Z).abs() > 0.999);
    run_command_line(app.world_mut(), "assert.ground_rect slam shown 3 4.5").expect("shown");
    assert!(run_command_line(app.world_mut(), "assert.ground_rect slam shown 3 2").is_err());
    assert!(run_command_line(app.world_mut(), "visual.set_ground_rect slam 0 4 1 1 1 1").is_err());
    run_command_line(
        app.world_mut(),
        "visual.set_ground_rect slam 3 6 0.2 0.8 1 0.3",
    )
    .expect("grown");
    app.update();
    let (_, grown) = child(&mut app).expect("still one child");
    assert!((grown.scale.y - 6.0).abs() < 1e-5);
    let owner = retreat_engine_api_entity(&mut app, "slam");
    app.world_mut()
        .entity_mut(owner)
        .remove::<retreat_engine_api::GroundRectVisual>();
    app.update();
    app.update();
    assert!(
        child(&mut app).is_none(),
        "the rect went with its component"
    );
    run_command_line(app.world_mut(), "assert.ground_rect slam gone").expect("gone");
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

#[test]
fn a_crystal_is_a_child_scaled_to_its_size_and_goes_with_the_component() {
    let mut app = app(true);
    run_command_line(app.world_mut(), "visual.spawn_prop shard 0 0.7 0").expect("prop");
    run_command_line(
        app.world_mut(),
        "visual.set_crystal shard 0.4 1.4 0.35 0.2 0.8 1 0.6",
    )
    .expect("crystal");
    assert!(
        run_command_line(app.world_mut(), "visual.set_crystal shard -1 1 1 1 1 1 0").is_err(),
        "a negative size is refused"
    );
    app.update();
    let child = |app: &mut App| {
        let mut query = app.world_mut().query::<(&Name, &Transform)>();
        query
            .iter(app.world())
            .find(|(name, _)| name.as_str() == "shard/crystal")
            .map(|(_, transform)| *transform)
    };
    let transform = child(&mut app).expect("the crystal child");
    assert!((transform.scale - Vec3::new(0.4, 1.4, 0.35)).length() < 1e-5);
    run_command_line(
        app.world_mut(),
        "visual.set_crystal shard 0.4 0.7 0.35 0.2 0.8 1 0.6",
    )
    .expect("lowered");
    app.update();
    assert!((child(&mut app).expect("still one child").scale.y - 0.7).abs() < 1e-5);
    let owner = retreat_engine_api_entity(&mut app, "shard");
    app.world_mut()
        .entity_mut(owner)
        .remove::<retreat_engine_api::CrystalVisual>();
    app.update();
    assert!(
        child(&mut app).is_none(),
        "the crystal went with its component"
    );
}

/// An app with Bevy's visibility propagation, for `HideVisuals`.
fn visibility_app() -> App {
    let mut app = App::new();
    app.add_plugins((MinimalPlugins, TransformPlugin, AssetPlugin::default()))
        .init_asset::<Mesh>()
        .init_asset::<StandardMaterial>()
        .init_asset::<bevy::mesh::skinning::SkinnedMeshInverseBindposes>()
        .add_plugins(bevy::camera::visibility::VisibilityPlugin)
        .add_plugins(RetreatCommandsPlugin::default())
        .add_plugins(VisualsPlugin);
    app.finish();
    app.cleanup();
    app
}

fn inherited(app: &App, entity: Entity) -> bool {
    app.world()
        .get::<InheritedVisibility>(entity)
        .expect("the entity has visibility")
        .get()
}

/// 2026-12-09 (Dungeon-Crawler's city boxes drawn over the houses): `HideVisuals` hides an entity
/// and its children without writing its own `Visibility`, so its owner's value survives the marker:
/// a box its prefab hid stays hidden when the marker goes, a shown one is shown again, and the owner
/// may change the value while the marker is on.
#[test]
fn hide_visuals_never_writes_the_entitys_own_visibility() {
    let mut app = visibility_app();
    let child = app
        .world_mut()
        .spawn((Name::new("box/part"), Visibility::Inherited))
        .id();
    let shown = app
        .world_mut()
        .spawn((
            Name::new("box"),
            Transform::default(),
            Visibility::Inherited,
        ))
        .add_child(child)
        .id();
    app.update();
    assert!(inherited(&app, shown) && inherited(&app, child));

    run_command_line(app.world_mut(), "visual.hide box").expect("hide runs");
    app.update();
    assert!(!inherited(&app, shown), "hidden by the marker");
    assert!(!inherited(&app, child), "its child too");
    assert_eq!(
        app.world().get::<Visibility>(shown),
        Some(&Visibility::Inherited),
        "its own value is untouched"
    );

    // Its owner hides it meanwhile (a prefab shown over the box), then the marker goes.
    app.world_mut().entity_mut(shown).insert(Visibility::Hidden);
    app.update();
    run_command_line(app.world_mut(), "visual.show box").expect("show runs");
    app.update();
    assert_eq!(
        app.world().get::<Visibility>(shown),
        Some(&Visibility::Hidden),
        "the owner's hide survives the marker's removal"
    );
    assert!(!inherited(&app, shown) && !inherited(&app, child));

    // The owner shows it again: drawn, child included.
    app.world_mut()
        .entity_mut(shown)
        .insert(Visibility::Inherited);
    app.update();
    assert!(inherited(&app, shown) && inherited(&app, child));

    // The owner shows it while the marker is on: still not drawn until the marker goes.
    run_command_line(app.world_mut(), "visual.hide box").expect("hide runs");
    app.update();
    app.world_mut()
        .entity_mut(shown)
        .insert(Visibility::Visible);
    app.update();
    assert!(!inherited(&app, shown) && !inherited(&app, child));
    run_command_line(app.world_mut(), "visual.show box").expect("show runs");
    app.update();
    assert!(inherited(&app, shown) && inherited(&app, child));
}

/// An entity without visibility components gets the neutral `Visibility::Inherited` with the marker,
/// so it and the children spawned below it later are held hidden.
#[test]
fn hide_visuals_on_an_entity_without_visibility_hides_children_added_later() {
    let mut app = visibility_app();
    let owner = app
        .world_mut()
        .spawn((Name::new("shot"), Transform::default(), HideVisuals))
        .id();
    app.update();
    assert_eq!(
        app.world().get::<Visibility>(owner),
        Some(&Visibility::Inherited)
    );
    let child = app
        .world_mut()
        .spawn((Name::new("shot/sphere"), Visibility::Inherited))
        .id();
    app.world_mut().entity_mut(owner).add_child(child);
    app.update();
    assert!(!inherited(&app, owner) && !inherited(&app, child));
    app.world_mut().entity_mut(owner).remove::<HideVisuals>();
    app.update();
    assert!(inherited(&app, owner) && inherited(&app, child));
}
