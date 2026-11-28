//! Interest filtering (CE3) and server-driven entities (CE4) over the in-process harness.

use bevy::prelude::*;
use retreat_engine::net::harness::{HarnessConfig, NetHarness};
use retreat_engine::net::link::LinkConditions;
use retreat_engine_api::{
    AppNetStateExt, NetInterestRadius, NetInterestZone, NetServerDriven, NetState, NetViewer,
    NetZoneWide, PhysicsBody, PhysicsVelocitySet, RetiredEntity,
};
use serde::{Deserialize, Serialize};

use crate::net_harness::make_app;

#[derive(Component, Clone, Debug, PartialEq, Serialize, Deserialize)]
struct Mark {
    value: i32,
}

impl NetState for Mark {
    const ID: &'static str = "test.mark";
}

fn app() -> App {
    let mut app = make_app();
    app.register_net_state::<Mark>();
    app
}

fn harness() -> NetHarness {
    let conditions = LinkConditions {
        latency_ticks: 3,
        jitter_ticks: 0,
        loss: 0.0,
    };
    let config = HarnessConfig {
        margin_ticks: 8,
        state_interval_ticks: 2,
        up: conditions,
        down: conditions,
        seed: 9,
    };
    let mut harness = NetHarness::new(config, &[], 2, app);
    for _ in 0..600 {
        if harness.all_joined() {
            harness.run_idle(40);
            return harness;
        }
        harness.run_idle(1);
    }
    panic!("the clients did not join within 600 ticks");
}

fn find(world: &mut World, name: &str) -> Option<Entity> {
    world
        .query_filtered::<(Entity, &Name), Without<RetiredEntity>>()
        .iter(world)
        .find(|(_, found)| found.as_str() == name)
        .map(|(entity, _)| entity)
}

fn mark(world: &mut World, name: &str) -> Option<i32> {
    let entity = find(world, name)?;
    world.get::<Mark>(entity).map(|mark| mark.value)
}

/// A bodyless thing at `x` in `zone` (`None`: unzoned).
fn spawn_thing(harness: &mut NetHarness, name: &str, zone: Option<&str>, x: f32, value: i32) {
    let world = harness.server_app.world_mut();
    let entity = world
        .spawn((
            Name::new(name.to_string()),
            Mark { value },
            Transform::from_xyz(x, 0.0, 0.0),
        ))
        .id();
    if let Some(zone) = zone {
        world
            .entity_mut(entity)
            .insert(NetInterestZone(zone.to_string()));
    }
}

/// Client `index`'s viewer, at `x` in `zone`.
fn spawn_viewer(harness: &mut NetHarness, index: usize, zone: &str, x: f32) -> Entity {
    let client_id = harness.client(index).id;
    harness
        .server_app
        .world_mut()
        .spawn((
            Name::new(format!("viewer_{index}")),
            Transform::from_xyz(x, 0.0, 0.0),
            NetInterestZone(zone.to_string()),
            NetViewer { client_id },
        ))
        .id()
}

#[test]
fn clients_get_only_what_is_in_their_zone_and_near_them() {
    let mut harness = harness();
    harness
        .server_app
        .world_mut()
        .insert_resource(NetInterestRadius(Some(50.0)));
    spawn_viewer(&mut harness, 0, "city", 0.0);
    spawn_viewer(&mut harness, 1, "dungeon", 500.0);
    spawn_thing(&mut harness, "everyone", None, 0.0, 1);
    spawn_thing(&mut harness, "fountain", Some("city"), 10.0, 2);
    spawn_thing(&mut harness, "far_house", Some("city"), 200.0, 3);
    spawn_thing(&mut harness, "monster", Some("dungeon"), 510.0, 4);
    harness.run_idle(80);
    let city = harness.client_apps[0].world_mut();
    assert_eq!(mark(city, "everyone"), Some(1));
    assert_eq!(mark(city, "fountain"), Some(2));
    assert_eq!(mark(city, "far_house"), None, "beyond the radius");
    assert_eq!(mark(city, "monster"), None, "another zone");
    let dungeon = harness.client_apps[1].world_mut();
    assert_eq!(mark(dungeon, "everyone"), Some(1));
    assert_eq!(mark(dungeon, "fountain"), None);
    assert_eq!(mark(dungeon, "monster"), Some(4));
}

#[test]
fn a_zone_wide_thing_reaches_every_viewer_of_its_zone_however_far() {
    let mut harness = harness();
    harness
        .server_app
        .world_mut()
        .insert_resource(NetInterestRadius(Some(50.0)));
    spawn_viewer(&mut harness, 0, "dungeon", 500.0);
    spawn_viewer(&mut harness, 1, "city", 0.0);
    spawn_thing(&mut harness, "portal", Some("dungeon"), 700.0, 5);
    spawn_thing(&mut harness, "far_rat", Some("dungeon"), 700.0, 6);
    let world = harness.server_app.world_mut();
    let portal = find(world, "portal").expect("spawned");
    world.entity_mut(portal).insert(NetZoneWide);
    harness.run_idle(80);
    let dungeon = harness.client_apps[0].world_mut();
    assert_eq!(
        mark(dungeon, "portal"),
        Some(5),
        "zone-wide: the radius does not apply"
    );
    assert_eq!(
        mark(dungeon, "far_rat"),
        None,
        "the same place without it is too far"
    );
    let city = harness.client_apps[1].world_mut();
    assert_eq!(mark(city, "portal"), None, "another zone never gets it");
}

#[test]
fn a_viewer_that_moves_away_loses_what_it_left_and_gets_it_back_on_return() {
    let mut harness = harness();
    harness
        .server_app
        .world_mut()
        .insert_resource(NetInterestRadius(Some(50.0)));
    let viewer = spawn_viewer(&mut harness, 0, "city", 0.0);
    spawn_viewer(&mut harness, 1, "city", 0.0);
    spawn_thing(&mut harness, "fountain", Some("city"), 10.0, 2);
    harness.run_idle(60);
    assert_eq!(
        mark(harness.client_apps[0].world_mut(), "fountain"),
        Some(2)
    );
    // The first client goes to the dungeon zone: the fountain leaves its picture, not the other's.
    harness.server_app.world_mut().entity_mut(viewer).insert((
        Transform::from_xyz(500.0, 0.0, 0.0),
        NetInterestZone("dungeon".to_string()),
    ));
    harness.run_idle(60);
    assert_eq!(mark(harness.client_apps[0].world_mut(), "fountain"), None);
    assert_eq!(
        mark(harness.client_apps[1].world_mut(), "fountain"),
        Some(2)
    );
    // Back in the city: it is there again, with its newest value.
    let world = harness.server_app.world_mut();
    let fountain = find(world, "fountain").expect("on the server");
    world.entity_mut(fountain).insert(Mark { value: 7 });
    world.entity_mut(viewer).insert((
        Transform::from_xyz(0.0, 0.0, 0.0),
        NetInterestZone("city".to_string()),
    ));
    harness.run_idle(60);
    assert_eq!(
        mark(harness.client_apps[0].world_mut(), "fountain"),
        Some(7)
    );
    for index in 0..2 {
        assert_eq!(harness.client(index).stats.refused_rollbacks, 0);
    }
}

#[test]
fn a_zoned_body_reaches_only_its_zone_and_without_a_viewer_nothing_zoned_arrives() {
    let mut harness = harness();
    spawn_viewer(&mut harness, 0, "dungeon", 0.0);
    let world = harness.server_app.world_mut();
    world.spawn((
        Name::new("crate"),
        PhysicsBody::character(0.5, 0.4),
        Transform::from_xyz(2.0, 0.9, 0.0),
        NetInterestZone("dungeon".to_string()),
    ));
    harness.run_idle(80);
    assert!(find(harness.client_apps[0].world_mut(), "crate").is_some());
    assert!(
        find(harness.client_apps[1].world_mut(), "crate").is_none(),
        "client 1 has no viewer"
    );
}

/// A server-driven character changes its velocity every few ticks, as an AI would. Clients take
/// the server's values and never rewind for it.
#[test]
fn server_driven_characters_cost_clients_no_corrections() {
    let mut harness = harness();
    let world = harness.server_app.world_mut();
    let monster = world
        .spawn((
            Name::new("monster"),
            PhysicsBody::character(0.5, 0.4),
            Transform::from_xyz(0.0, 5.0, 0.0),
            NetServerDriven,
            Mark { value: 1 },
        ))
        .id();
    harness.run_idle(40);
    let before: Vec<u64> = (0..2)
        .map(|index| harness.client(index).stats.corrections)
        .collect();
    for step in 0..12 {
        let world = harness.server_app.world_mut();
        let direction = if step % 2 == 0 { 1.0 } else { -1.0 };
        world.entity_mut(monster).insert((
            PhysicsVelocitySet(Vec3::new(direction * 3.0, 0.0, 0.0)),
            Mark { value: step },
        ));
        harness.run_idle(10);
    }
    harness
        .server_app
        .world_mut()
        .entity_mut(monster)
        .insert(PhysicsVelocitySet(Vec3::ZERO));
    harness.run_idle(40);
    let server_x = harness
        .server_app
        .world()
        .get::<Transform>(monster)
        .expect("on the server")
        .translation
        .x;
    for (index, corrections_before) in before.iter().enumerate() {
        assert_eq!(
            harness.client(index).stats.corrections,
            *corrections_before,
            "client {index} corrected for a server-driven character"
        );
        let world = harness.client_apps[index].world_mut();
        assert_eq!(mark(world, "monster"), Some(11));
        let entity = find(world, "monster").expect("on the client");
        let x = world.get::<Transform>(entity).expect("pose").translation.x;
        assert!(
            (x - server_x).abs() < 0.05,
            "client {index} x {x}, server {server_x}"
        );
    }
}

#[test]
fn an_unchanged_thing_comes_back_to_a_viewer_that_returns() {
    let mut harness = harness();
    harness
        .server_app
        .world_mut()
        .insert_resource(NetInterestRadius(Some(50.0)));
    let viewer = spawn_viewer(&mut harness, 0, "city", 0.0);
    spawn_viewer(&mut harness, 1, "city", 0.0);
    spawn_thing(&mut harness, "fountain", Some("city"), 10.0, 2);
    harness.run_idle(60);
    assert_eq!(
        mark(harness.client_apps[0].world_mut(), "fountain"),
        Some(2)
    );
    harness.server_app.world_mut().entity_mut(viewer).insert((
        Transform::from_xyz(500.0, 0.0, 0.0),
        NetInterestZone("dungeon".to_string()),
    ));
    harness.run_idle(60);
    assert_eq!(mark(harness.client_apps[0].world_mut(), "fountain"), None);
    // Back, and nothing about the fountain changed meanwhile.
    harness.server_app.world_mut().entity_mut(viewer).insert((
        Transform::from_xyz(0.0, 0.0, 0.0),
        NetInterestZone("city".to_string()),
    ));
    harness.run_idle(60);
    assert_eq!(
        mark(harness.client_apps[0].world_mut(), "fountain"),
        Some(2)
    );
}

#[test]
fn a_thing_already_there_reaches_a_viewer_that_appears_later() {
    let mut harness = harness();
    harness
        .server_app
        .world_mut()
        .insert_resource(NetInterestRadius(Some(50.0)));
    spawn_thing(&mut harness, "fountain", Some("city"), 10.0, 2);
    spawn_viewer(&mut harness, 1, "city", 0.0);
    harness.run_idle(60);
    assert_eq!(
        mark(harness.client_apps[0].world_mut(), "fountain"),
        None,
        "no viewer yet"
    );
    spawn_viewer(&mut harness, 0, "city", 0.0);
    harness.run_idle(60);
    assert_eq!(
        mark(harness.client_apps[0].world_mut(), "fountain"),
        Some(2)
    );
}
