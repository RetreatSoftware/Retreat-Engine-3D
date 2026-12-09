//! The interest grid gives exactly the audience of the per-entity rule (seeded random scenes), and
//! what it saves (`cargo test -p retreat_engine --lib interest_grid -- --nocapture`).

use std::collections::BTreeSet;
use std::time::{Duration, Instant};

use retreat_rng::RetreatRng;

use super::*;

const ZONES: [&str; 4] = [
    "city",
    "mines_1",
    "mines_2",
    "the_long_zone_name_of_a_dungeon",
];

fn pick<T: Copy>(rng: &mut RetreatRng, items: &[T]) -> T {
    items[(rng.next_u64() % items.len() as u64) as usize]
}

fn chance(rng: &mut RetreatRng, probability: f32) -> bool {
    rng.next_f32() < probability
}

/// A coordinate: mostly in a small area (many entities share columns and sit on their edges),
/// sometimes exactly on a column edge, sometimes far or not finite.
fn coordinate(rng: &mut RetreatRng, radius: Option<f32>) -> f32 {
    let roll = rng.next_f32();
    if roll < 0.80 {
        rng.range_f32(-120.0, 120.0)
    } else if roll < 0.90 {
        // On a column edge, or on the hysteresis edge of a viewer at a column edge.
        let cell = radius.map_or(1.0, |r| (r.abs() * (1.0 + INTEREST_HYSTERESIS)).max(1.0));
        let steps = (rng.next_u64() % 7) as f32 - 3.0;
        if cell.is_finite() {
            steps * cell
        } else {
            steps
        }
    } else if roll < 0.95 {
        pick(rng, &[1.0e6, -1.0e6, 1.5e6, 3.0e9, -7.0e12])
    } else {
        pick(
            rng,
            &[f32::INFINITY, f32::NEG_INFINITY, f32::NAN, 0.0, -0.0],
        )
    }
}

fn position(rng: &mut RetreatRng, radius: Option<f32>) -> Vec3 {
    Vec3::new(
        coordinate(rng, radius),
        rng.range_f32(-5.0, 5.0),
        coordinate(rng, radius),
    )
}

fn radius(rng: &mut RetreatRng) -> Option<f32> {
    let roll = rng.next_f32();
    if roll < 0.15 {
        None
    } else if roll < 0.85 {
        Some(rng.range_f32(0.5, 70.0))
    } else {
        Some(pick(
            rng,
            &[0.0, 0.3, -5.0, 60.0, f32::INFINITY, f32::NAN, 1.0e7],
        ))
    }
}

/// The same scene through the grid and the rule, for every client (with and without a viewer).
fn check_scene(seed: u64) {
    let mut rng = RetreatRng::from_seed(seed);
    let radius = radius(&mut rng);
    let clients: Vec<ConnectionId> = (1..=6).collect();
    let count = (rng.next_u64() % 300) as usize;
    let entities: Vec<InterestEntity> = (0..count)
        .map(|_| InterestEntity {
            private: chance(&mut rng, 0.1).then(|| pick(&mut rng, &[1, 2, 3, 99])),
            zoned: chance(&mut rng, 0.85).then(|| {
                (
                    pick(&mut rng, &ZONES),
                    position(&mut rng, radius),
                    chance(&mut rng, 0.05),
                )
            }),
        })
        .collect();
    let grid = InterestGrid::build(&entities, radius);
    for id in &clients {
        let viewer = chance(&mut rng, 0.85).then(|| {
            // Often right on an entity, to test the distance zero and the edges around it.
            let at = if count > 0 && chance(&mut rng, 0.3) {
                let other = &entities[(rng.next_u64() % count as u64) as usize];
                other.zoned.map_or(Vec3::ZERO, |(_, at, _)| at)
                    + Vec3::X * pick(&mut rng, &[0.0, 1.0e-3, -1.0e-3])
            } else {
                position(&mut rng, radius)
            };
            (pick(&mut rng, &ZONES), at)
        });
        let seen: BTreeSet<usize> = (0..count).filter(|_| chance(&mut rng, 0.4)).collect();
        let by_grid = grid.audience(*id, viewer, |index| seen.contains(&index));
        let by_rule = audience_by_rule(&entities, radius, *id, viewer, |index| {
            seen.contains(&index)
        });
        assert_eq!(
            by_grid, by_rule,
            "seed {seed}, client {id}, viewer {viewer:?}, radius {radius:?}: the grid's audience \
             differs from the per-entity rule"
        );
    }
}

#[test]
fn the_grid_gives_the_audience_of_the_per_entity_rule_in_random_scenes() {
    for seed in 0..2000 {
        check_scene(seed);
    }
}

#[test]
fn a_viewer_sees_near_zone_wide_and_unzoned_entities_and_nothing_of_other_zones() {
    let entities = [
        InterestEntity {
            private: None,
            zoned: None,
        },
        InterestEntity {
            private: None,
            zoned: Some(("city", Vec3::new(10.0, 0.0, 0.0), false)),
        },
        InterestEntity {
            private: None,
            zoned: Some(("city", Vec3::new(500.0, 0.0, 0.0), false)),
        },
        InterestEntity {
            private: None,
            zoned: Some(("city", Vec3::new(900.0, 0.0, 0.0), true)),
        },
        InterestEntity {
            private: None,
            zoned: Some(("mines", Vec3::ZERO, false)),
        },
        InterestEntity {
            private: Some(2),
            zoned: Some(("city", Vec3::ZERO, false)),
        },
    ];
    let grid = InterestGrid::build(&entities, Some(60.0));
    let audience = grid.audience(1, Some(("city", Vec3::ZERO)), |_| false);
    assert_eq!(audience.visible, [true, true, false, true, false, false]);
    assert_eq!(audience.zoned_visible, [1, 3]);
    let owner = grid.audience(2, Some(("city", Vec3::ZERO)), |_| false);
    assert!(owner.visible[5]);
    let nobody = grid.audience(3, None, |_| false);
    assert_eq!(nobody.visible, [true, false, false, false, false, false]);
}

/// A crawler-like server: `zones` places 150 m apart, `per_zone` entities spread over 100 m in each,
/// `viewers` clients spread over the zones, radius 60 m (the crawler's).
struct Scene {
    names: Vec<String>,
    zone_names: Vec<String>,
    positions: Vec<(usize, Vec3)>,
    viewers: Vec<(ConnectionId, usize, Vec3)>,
}

fn scene(zones: usize, per_zone: usize, viewers: usize) -> Scene {
    let mut rng = RetreatRng::from_seed(7);
    let zone_names: Vec<String> = (0..zones).map(|zone| format!("zone_{zone}")).collect();
    let mut positions = Vec::new();
    for zone in 0..zones {
        let origin = Vec3::new(zone as f32 * 150.0, 0.0, 0.0);
        for _ in 0..per_zone {
            let offset = Vec3::new(rng.range_f32(-50.0, 50.0), 0.0, rng.range_f32(-50.0, 50.0));
            positions.push((zone, origin + offset));
        }
    }
    let names = (0..positions.len())
        .map(|index| format!("monster/zone/{index}"))
        .collect();
    let viewers = (0..viewers)
        .map(|client| {
            let zone = client % zones;
            let origin = Vec3::new(zone as f32 * 150.0, 0.0, 0.0);
            let offset = Vec3::new(rng.range_f32(-50.0, 50.0), 0.0, rng.range_f32(-50.0, 50.0));
            (client as ConnectionId + 1, zone, origin + offset)
        })
        .collect();
    Scene {
        names,
        zone_names,
        positions,
        viewers,
    }
}

/// Time of `broadcasts` broadcasts' audiences for every viewer, as the server computes them: the
/// per-client `seen` names (a `BTreeSet<String>`) read for the hysteresis and rebuilt from the
/// zoned entities shown.
fn time_audiences(scene: &Scene, broadcasts: usize, use_grid: bool) -> (Duration, usize) {
    let entities: Vec<InterestEntity> = scene
        .positions
        .iter()
        .map(|(zone, at)| InterestEntity {
            private: None,
            zoned: Some((scene.zone_names[*zone].as_str(), *at, false)),
        })
        .collect();
    let mut seen: Vec<BTreeSet<String>> = vec![BTreeSet::new(); scene.viewers.len()];
    let mut shown = 0;
    let start = Instant::now();
    for _ in 0..broadcasts {
        let grid = use_grid.then(|| InterestGrid::build(&entities, Some(60.0)));
        for (slot, (id, zone, at)) in scene.viewers.iter().enumerate() {
            let viewer = Some((scene.zone_names[*zone].as_str(), *at));
            let was_seen = |index: usize| seen[slot].contains(&scene.names[index]);
            let audience = match &grid {
                Some(grid) => grid.audience(*id, viewer, was_seen),
                None => audience_by_rule(&entities, Some(60.0), *id, viewer, was_seen),
            };
            shown += audience.zoned_visible.len();
            seen[slot] = audience
                .zoned_visible
                .iter()
                .map(|index| scene.names[*index].clone())
                .collect();
        }
    }
    (start.elapsed(), shown)
}

/// The measurement of scaling plan S4 (numbers in the engine `CLAUDE.md`, "Interest grid"). Prints
/// the time per broadcast of the per-entity rule and of the grid; checks both showed the same.
#[test]
fn measure_the_grid_against_the_per_entity_rule() {
    let broadcasts = 20;
    for (zones, per_zone, viewers) in [(13, 50, 32), (13, 200, 32), (4, 500, 100)] {
        let scene = scene(zones, per_zone, viewers);
        // Alternating runs, the fastest of three each: other work on the PC only slows a run.
        let mut rule = Duration::MAX;
        let mut grid = Duration::MAX;
        let mut rule_shown = 0;
        let mut grid_shown = 0;
        for _ in 0..3 {
            let (time, shown) = time_audiences(&scene, broadcasts, false);
            rule = rule.min(time);
            rule_shown = shown;
            let (time, shown) = time_audiences(&scene, broadcasts, true);
            grid = grid.min(time);
            grid_shown = shown;
        }
        assert_eq!(
            rule_shown, grid_shown,
            "the grid and the rule showed different entities"
        );
        println!(
            "interest-grid entities={} viewers={viewers} rule_us_per_broadcast={:.0} grid_us_per_broadcast={:.0} shown_per_viewer={:.0}",
            zones * per_zone,
            rule.as_secs_f64() * 1e6 / broadcasts as f64,
            grid.as_secs_f64() * 1e6 / broadcasts as f64,
            rule_shown as f64 / (broadcasts * viewers) as f64,
        );
    }
}
