//! Lag compensation (contract `retreat_engine_api/src/lag_compensation.rs`): the history of where
//! moving bodies were, by server tick, and casts against it.
//!
//! - The **server** records every replicated body after each tick, [`MAX_REWIND_TICKS`] deep.
//! - A **client** records the states it receives from the server (the same numbers), so its
//!   prediction of a shot and its drawing of other players use what the server will use. It also
//!   keeps the view tick ([`ViewClock`]): a little behind the newest state, advancing at the
//!   server's pace (a client that slows its clock to drain input lead moves the view further per
//!   tick, so other players do not slow down on screen).
//! - Between two recorded ticks a pose is interpolated linearly; outside the history the nearest
//!   record is used. History is not part of rewinds: it only ever holds the server's past.
//! - An entity the server held back in a state (send budget, scaling plan S3: its values there are
//!   older than the tick) is not recorded at that tick but marked *held*; it is drawn interpolated
//!   between its records on either side of the held ticks, so it neither vanishes nor jumps back.
//!
//! Command: `assert.lag_ray_hit <name> <view_tick> <ox> <oy> <oz> <dx> <dy> <dz> <max>`.

use std::collections::{BTreeMap, BTreeSet};

use bevy::prelude::*;
use retreat_engine_api::{
    MAX_REWIND_TICKS, NetPose, NetState, NetViewTick, PhysicsBody, RetiredEntity, decode_net_state,
};

use super::body_state::BodyState;
use super::module_state::ModuleState;

/// How far behind the newest server state a client draws other players: room for the broadcast
/// interval and some jitter (about 100 ms).
pub const VIEW_DELAY_TICKS: f64 = 6.0;
/// A client keeps more than the server: its view may lag behind its newest state.
pub const CLIENT_HISTORY_TICKS: u64 = MAX_REWIND_TICKS * 4;
/// Part of the difference to the wanted view tick closed each tick.
const VIEW_CORRECTION: f64 = 0.05;
/// A view this far from where it should be jumps there.
const VIEW_SNAP_TICKS: f64 = 32.0;

/// Where one body was.
#[derive(Clone, Debug, PartialEq)]
pub struct PastBody {
    /// `None` for a bodyless [`NetPose`] entity: it can be drawn in the past but not hit.
    pub description: Option<PhysicsBody>,
    pub translation: Vec3,
    pub rotation: Quat,
}

/// A bodyless entity's name and synced pose.
pub type NamedPose = (String, NetPose);

/// The live [`NetPose`] entities of `world` without a body (what a server records).
pub fn read_net_poses(world: &mut World) -> Vec<NamedPose> {
    world
        .query_filtered::<(&Name, &NetPose), (Without<PhysicsBody>, Without<RetiredEntity>)>()
        .iter(world)
        .map(|(name, pose)| (name.as_str().to_string(), *pose))
        .collect()
}

/// The poses among received module states (what a client records).
pub fn net_poses_in(states: &[ModuleState]) -> Vec<NamedPose> {
    states
        .iter()
        .filter(|state| state.id == NetPose::ID)
        .filter_map(|state| {
            let pose = decode_net_state::<NetPose>(&state.data).ok()?;
            Some((state.entity.clone(), pose))
        })
        .collect()
}

/// A recorded step longer than this (metres, from an entity's previous record to its next) is a
/// *jump* (a teleport, a respawn, a travel, a long held-back gap): the entity is then rewound by
/// every cast until the jump leaves the rewound ticks, and the step does not widen the reach of
/// every other entity (scaling plan S5). Only a speed choice: any value gives the same hits.
pub const MAX_ORDINARY_STEP: f32 = 1.0;

/// Rounding room added to a near-only reach (metres, plus a relative part), so an entity whose
/// interpolated pose just touches a cast is never skipped by `f32` rounding.
const NEAR_REACH_SLACK: f32 = 1e-3;
const NEAR_REACH_RELATIVE_SLACK: f32 = 1e-5;

/// An entity's newest record and what bounds how far it can have been from it (scaling plan S5).
#[derive(Clone, Debug, PartialEq)]
struct Anchor {
    /// The tick of its newest record.
    tick: u64,
    translation: Vec3,
    /// The largest bounding radius plus shape offset of any of its body records since it appeared:
    /// its shape's bounding sphere around `translation` always fits in this.
    reach: f32,
    /// The newest tick with a step of it longer than [`MAX_ORDINARY_STEP`] (or not finite).
    jumped_at: Option<u64>,
}

/// Where the moving bodies were, by server tick.
///
/// **Near-only rewind (decided 2026-12-09, scaling plan S5).** Besides the records it keeps, per
/// entity, its newest record ([`Anchor`]) and, per tick, the longest ordinary step any entity made
/// into that tick. An entity's pose at a view tick lies on the segments between its records from
/// there to its newest one, so it is within the sum of those steps of its anchor. [`Self::near`]
/// interpolates only the entities whose anchor, grown by that sum, its shape and the entity's own
/// jumps, may reach a cast; [`Self::at`] (the full rewind) interpolates every entity. The same
/// casts hit the same bodies with both (seeded property tests in this file and in
/// `physics_queries/near_rewind_tests.rs`).
#[derive(Resource, Debug, Default)]
pub struct PoseHistory {
    ticks: BTreeMap<u64, BTreeMap<String, PastBody>>,
    /// Per tick: the entities held back in that state (left out of `ticks`).
    held: BTreeMap<u64, BTreeSet<String>>,
    /// Per entity name with a record in `ticks`: its newest record.
    anchors: BTreeMap<String, Anchor>,
    /// Per tick: the longest ordinary step (at most [`MAX_ORDINARY_STEP`]) any entity made from its
    /// previous record to its record at that tick.
    steps: BTreeMap<u64, f32>,
}

/// The radius of a recorded entity's shape around its translation (0 for a bodyless pose).
fn record_reach(body: &PastBody) -> f32 {
    body.description.as_ref().map_or(0.0, |description| {
        crate::cast_index::bounding_radius(description.shape) + description.shape_offset.length()
    })
}

impl PoseHistory {
    /// Records the state after server tick `tick`, keeping `depth` ticks.
    pub fn record(&mut self, tick: u64, bodies: &[BodyState], poses: &[NamedPose], depth: u64) {
        self.record_held(tick, bodies, poses, depth, &BTreeSet::new());
    }

    /// Records the state after server tick `tick` in which the server held back the entities
    /// `held` (their poses there are older than the tick: not recorded, see the module docs).
    pub fn record_held(
        &mut self,
        tick: u64,
        bodies: &[BodyState],
        poses: &[NamedPose],
        depth: u64,
        held: &BTreeSet<String>,
    ) {
        let mut recorded: BTreeMap<String, PastBody> = bodies
            .iter()
            .filter(|body| !held.contains(&body.name))
            .map(|body| {
                let past = PastBody {
                    description: Some(body.description.clone()),
                    translation: body.translation,
                    rotation: body.rotation,
                };
                (body.name.clone(), past)
            })
            .collect();
        for (name, pose) in poses.iter().filter(|(name, _)| !held.contains(name)) {
            recorded.entry(name.clone()).or_insert(PastBody {
                description: None,
                translation: pose.translation,
                rotation: pose.rotation,
            });
        }
        let in_order = self.newest().is_none_or(|newest| tick > newest);
        if in_order {
            self.note_anchors(tick, &recorded);
        }
        self.ticks.insert(tick, recorded);
        if held.is_empty() {
            self.held.remove(&tick);
        } else {
            self.held.insert(tick, held.clone());
        }
        let newest = self.newest().unwrap_or(tick);
        self.ticks.retain(|old, _| newest - old <= depth);
        self.held
            .retain(|old, _| newest.saturating_sub(*old) <= depth);
        if in_order {
            let oldest = self.ticks.keys().next().copied().unwrap_or(newest);
            self.steps.retain(|step_tick, _| *step_tick >= oldest);
            self.anchors.retain(|_, anchor| anchor.tick >= oldest);
        } else {
            // A tick recorded again or out of order (not done by the server or client today):
            // the anchors and steps are rebuilt from the records, so they never go stale.
            self.rebuild_anchors();
        }
    }

    /// Moves the anchors to the records of `tick` (newer than every recorded tick) and notes the
    /// longest ordinary step made into it.
    fn note_anchors(&mut self, tick: u64, recorded: &BTreeMap<String, PastBody>) {
        let mut longest = 0.0_f32;
        let mut appeared: Vec<(String, Anchor)> = Vec::new();
        // Both are sorted by name: one walk side by side instead of a search per entity.
        let mut anchors = self.anchors.iter_mut().peekable();
        for (name, body) in recorded {
            while anchors
                .peek()
                .is_some_and(|(anchored, _)| anchored.as_str() < name.as_str())
            {
                anchors.next();
            }
            let reach = record_reach(body);
            match anchors.peek_mut() {
                Some((anchored, anchor)) if anchored.as_str() == name.as_str() => {
                    let step = anchor.translation.distance(body.translation);
                    if step.is_finite() && step <= MAX_ORDINARY_STEP {
                        longest = longest.max(step);
                    } else {
                        anchor.jumped_at = Some(tick);
                    }
                    anchor.tick = tick;
                    anchor.translation = body.translation;
                    anchor.reach = anchor.reach.max(reach);
                }
                _ => appeared.push((
                    name.clone(),
                    Anchor {
                        tick,
                        translation: body.translation,
                        reach,
                        jumped_at: None,
                    },
                )),
            }
        }
        self.anchors.extend(appeared);
        self.steps.insert(tick, longest);
    }

    /// Rebuilds the anchors and steps from the kept records, oldest tick first.
    fn rebuild_anchors(&mut self) {
        self.anchors.clear();
        self.steps.clear();
        let ticks = std::mem::take(&mut self.ticks);
        for (tick, recorded) in &ticks {
            self.note_anchors(*tick, recorded);
        }
        self.ticks = ticks;
    }

    fn is_held(&self, tick: u64, name: &str) -> bool {
        self.held.get(&tick).is_some_and(|held| held.contains(name))
    }

    /// Where `name` was at `view` (`before` is the newest recorded tick at or before it): between
    /// its newest record at or before `before` and its next record, skipping ticks where it was
    /// held back. `None` when it is not in the history there (gone, or not yet there).
    fn pose_at(&self, name: &str, before: u64, view: f64) -> Option<PastBody> {
        let mut earlier = None;
        for (tick, recorded) in self.ticks.range(..=before).rev() {
            if let Some(body) = recorded.get(name) {
                earlier = Some((*tick, body));
                break;
            }
            if !self.is_held(*tick, name) {
                return None;
            }
        }
        let (earlier_tick, earlier_body) = earlier?;
        let mut later = None;
        for (tick, recorded) in self.ticks.range(earlier_tick + 1..) {
            if let Some(body) = recorded.get(name) {
                later = Some((*tick, body));
                break;
            }
            if !self.is_held(*tick, name) {
                break;
            }
        }
        let mut body = earlier_body.clone();
        if let Some((later_tick, later_body)) = later {
            let span = (later_tick - earlier_tick) as f64;
            let fraction = ((view - earlier_tick as f64) / span).clamp(0.0, 1.0) as f32;
            body.translation = body.translation.lerp(later_body.translation, fraction);
            body.rotation = body.rotation.slerp(later_body.rotation, fraction);
        }
        Some(body)
    }

    pub fn newest(&self) -> Option<u64> {
        self.ticks.keys().next_back().copied()
    }

    /// `view` clamped to the recorded ticks and the newest recorded tick at or before it.
    fn clamp_view(&self, view: f64) -> Option<(f64, u64)> {
        let (first, last) = (*self.ticks.keys().next()?, self.newest()?);
        let view = view.clamp(first as f64, last as f64);
        let (before, _) = self.ticks.range(..=view.floor() as u64).next_back()?;
        Some((view, *before))
    }

    /// Whether `name` has a pose at `view` in [`Self::at`]. `false` with no history.
    pub fn is_at(&self, name: &str, view: f64) -> bool {
        self.clamp_view(view)
            .is_some_and(|(view, before)| self.pose_at(name, before, view).is_some())
    }

    /// The near-only rewind (see the type docs): exactly the entries of [`Self::at`] whose entity
    /// may lie within reach, in name order, for every entity that `may_reach(translation, reach)`
    /// does not rule out. `may_reach` must answer true for every translation whose sphere of
    /// radius `reach` may touch what is cast (a swept box test). Entities it rules out are not
    /// interpolated at all; an entry it keeps is identical to the one in [`Self::at`]. Empty with
    /// no history.
    pub fn near(
        &self,
        view: f64,
        may_reach: impl Fn(Vec3, f32) -> bool,
    ) -> Vec<(String, PastBody)> {
        let Some((view, before)) = self.clamp_view(view) else {
            return Vec::new();
        };
        // The longest an entity's ordinary steps after `before` can carry it from its pose at the
        // view to its anchor: steps are attributed to the tick of the record they end at.
        let travel: f32 = self.steps.range(before + 1..).map(|(_, step)| *step).sum();
        let mut near = Vec::new();
        for (name, anchor) in &self.anchors {
            let jumped = anchor.jumped_at.is_some_and(|tick| tick > before);
            let grow = anchor.reach + travel;
            let slack = NEAR_REACH_SLACK
                + NEAR_REACH_RELATIVE_SLACK * (anchor.translation.abs().max_element() + grow);
            let reach = grow + slack;
            let unbounded = !anchor.translation.is_finite() || !reach.is_finite();
            if !jumped && !unbounded && !may_reach(anchor.translation, reach) {
                continue;
            }
            if let Some(body) = self.pose_at(name, before, view) {
                near.push((name.clone(), body));
            }
        }
        near
    }

    /// Every body at `view` (clamped to the recorded ticks), or `None` with no history. A body
    /// recorded on only one side of `view` is where that record has it.
    pub fn at(&self, view: f64) -> Option<BTreeMap<String, PastBody>> {
        let (view, before) = self.clamp_view(view)?;
        let (before, low) = self.ticks.get_key_value(&before)?;
        let mut names: BTreeSet<&str> = low.keys().map(String::as_str).collect();
        if let Some(held) = self.held.get(before) {
            names.extend(held.iter().map(String::as_str));
        }
        Some(
            names
                .into_iter()
                .filter_map(|name| {
                    let body = self.pose_at(name, *before, view)?;
                    Some((name.to_string(), body))
                })
                .collect(),
        )
    }
}

/// A client's view tick.
#[derive(Resource, Debug, Default)]
pub struct ViewClock {
    view: Option<f64>,
    /// Server ticks the view moves per client tick.
    step: f64,
}

impl ViewClock {
    /// Server ticks the view moves per client tick (what a frame between two ticks adds a part of).
    pub fn step(&self) -> f64 {
        self.step
    }

    /// One live tick of the client, with the newest server tick it has a state of. `step` is how
    /// many server ticks pass meanwhile (above 1 while the client's clock runs slow).
    pub fn advance(&mut self, newest: u64, step: f64) -> f64 {
        self.step = step;
        let wanted = (newest as f64 - VIEW_DELAY_TICKS).max(1.0);
        let next = match self.view {
            Some(view) if (view + step - wanted).abs() <= VIEW_SNAP_TICKS => {
                let advanced = view + step;
                advanced + (wanted - advanced) * VIEW_CORRECTION
            }
            _ => wanted,
        };
        // Never past what is known, never backwards by correction alone.
        let next = next.min(newest as f64);
        self.view = Some(next);
        next
    }
}

/// Advances a client's view tick (`FixedLast`, live ticks).
pub(crate) fn advance_view(world: &mut World, step: f64) {
    let Some(newest) = world.resource::<PoseHistory>().newest() else {
        return;
    };
    let view = world.resource_mut::<ViewClock>().advance(newest, step);
    world.insert_resource(NetViewTick(Some(view)));
}

#[cfg(test)]
mod tests {
    use super::*;
    use retreat_engine_api::Replicated;

    fn body(x: f32) -> Vec<BodyState> {
        vec![BodyState {
            name: "a".to_string(),
            description: PhysicsBody::dynamic_cube(1.0),
            translation: Vec3::new(x, 0.0, 0.0),
            rotation: Quat::IDENTITY,
            linear_velocity: Vec3::ZERO,
            angular_velocity: Vec3::ZERO,
            sleeping: false,
            synced: Replicated::full().kinds.into_iter().collect(),
        }]
    }

    fn x_at(history: &PoseHistory, view: f64) -> f32 {
        history.at(view).expect("history")["a"].translation.x
    }

    #[test]
    fn poses_are_interpolated_and_clamped_to_what_is_kept() {
        let mut history = PoseHistory::default();
        assert!(history.at(3.0).is_none());
        for tick in (10..=30).step_by(2) {
            history.record(tick, &body(tick as f32), &[], 10);
        }
        assert_eq!(x_at(&history, 25.0), 25.0);
        assert_eq!(x_at(&history, 25.5), 25.5);
        assert_eq!(x_at(&history, 99.0), 30.0);
        assert_eq!(x_at(&history, 1.0), 20.0, "older ticks are gone");
    }

    #[test]
    fn a_held_back_body_is_drawn_between_its_records_not_at_its_old_value() {
        let mut history = PoseHistory::default();
        let held: BTreeSet<String> = ["a".to_string()].into();
        history.record(10, &body(10.0), &[], 64);
        // Ticks 12 and 14 carry an old value (10) of a held-back body: not recorded.
        history.record_held(12, &body(10.0), &[], 64, &held);
        history.record_held(14, &body(10.0), &[], 64, &held);
        history.record(16, &body(16.0), &[], 64);
        assert_eq!(
            x_at(&history, 13.0),
            13.0,
            "between its records at 10 and 16"
        );
        assert_eq!(x_at(&history, 12.0), 12.0);
        // Held at the newest tick: it stays at its last record, never vanishes.
        history.record_held(18, &body(16.0), &[], 64, &held);
        assert_eq!(x_at(&history, 18.0), 16.0);
        // A body that is simply gone at a tick (not held) is gone there.
        history.record(20, &[], &[], 64);
        assert!(!history.at(20.0).expect("history").contains_key("a"));
    }

    #[test]
    fn the_near_only_rewind_skips_far_entities_but_never_a_jump_inside_the_window() {
        let mut history = PoseHistory::default();
        for tick in 10..=20 {
            // Walks 0.5 m a tick, then jumps 100 m at tick 16.
            let x = if tick < 16 {
                tick as f32 * 0.5
            } else {
                100.0 + tick as f32 * 0.5
            };
            history.record(tick, &body(x), &[], 64);
        }
        let names = |history: &PoseHistory, view: f64, may_reach: &dyn Fn(Vec3, f32) -> bool| {
            history
                .near(view, may_reach)
                .into_iter()
                .map(|(name, body)| (name, body.translation.x))
                .collect::<Vec<_>>()
        };
        let nothing_near = |_: Vec3, _: f32| false;
        // Before the jump the view must rewind it even though its anchor is far.
        assert_eq!(
            names(&history, 12.5, &nothing_near),
            vec![("a".to_string(), 6.25)]
        );
        assert_eq!(history.near(12.5, |_, _| true), {
            let at = history.at(12.5).expect("history");
            at.into_iter().collect::<Vec<_>>()
        });
        // After the jump only ordinary steps remain: a far cast skips it.
        assert!(names(&history, 17.0, &nothing_near).is_empty());
        // The reach grows by the steps since the view: 3 ticks of 0.5 m from 17 to 20.
        let reach_from_18 = std::cell::Cell::new(0.0);
        history.near(17.0, |_, reach| {
            reach_from_18.set(reach);
            true
        });
        let shape = crate::cast_index::bounding_radius(PhysicsBody::dynamic_cube(1.0).shape);
        assert!((reach_from_18.get() - (shape + 1.5)).abs() < 0.01);
        // A tick recorded again rebuilds the bookkeeping: same answers.
        history.record(20, &body(110.0), &[], 64);
        assert_eq!(history.near(17.0, |_, _| true).len(), 1);
        assert!(names(&history, 12.5, &nothing_near).len() == 1);
    }

    #[test]
    fn the_view_advances_with_the_clock_and_stays_behind_the_newest_state() {
        let mut clock = ViewClock::default();
        assert_eq!(clock.advance(100, 1.0), 94.0);
        // States arrive every other tick.
        let mut view = 94.0;
        for step in 1..200u64 {
            let newest = 100 + step / 2 * 2;
            let next = clock.advance(newest, 1.0);
            assert!(next > view, "moves forward");
            assert!(next <= newest as f64);
            view = next;
        }
        assert!((299.0 - VIEW_DELAY_TICKS - view).abs() < 2.0, "{view}");
        assert_eq!(clock.advance(1000, 1.0), 994.0, "a long gap jumps");
    }

    #[test]
    fn a_slow_client_clock_still_moves_the_view_at_the_servers_pace() {
        let mut clock = ViewClock::default();
        clock.advance(100, 2.0);
        // Half speed: the server runs two ticks per client tick.
        let mut view = 94.0;
        for step in 1..100u64 {
            let next = clock.advance(100 + step * 2, 2.0);
            assert!((next - view - 2.0).abs() < 1e-9, "{}", next - view);
            view = next;
        }
        assert_eq!(clock.step(), 2.0);
    }
}
