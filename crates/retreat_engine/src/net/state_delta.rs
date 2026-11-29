//! Delta encoding of server states: the one place that decides which bodies a state message lists
//! and how a client rebuilds the whole state from it.
//!
//! **Rule (decided, FRAMEWORK.md §12 / CLAUDE.md "Networking").** A body or module state value that is
//! bit-identical to the one the server broadcast last time is *resting*. A resting one is listed for
//! [`LISTED_UNCHANGED_BROADCASTS`] more broadcasts after it stopped changing (so one lost chunk does not
//! hide it) and is then omitted. Every [`FULL_STATE_EVERY_BROADCASTS`]-th broadcast, the first one after
//! a client joins, and every broadcast in which something disappeared is a *full* state that lists
//! everything; a full state is what removes a body or value from the client's picture of the world,
//! because an omitted one is "unchanged", never "gone".
//!
//! [`split_into_chunks`] cuts a state into datagram-sized messages. The client keeps the last listed
//! value of everything ([`StateAssembler`]) and fills omitted ones in from it, so
//! `process_client_states` still compares and corrects whole, sorted lists. A delta that arrives before
//! the client has seen any full state is discarded. The server encodes per client (each has its own
//! encoder), because each client may see a different part of the world (`NetPrivateTo`, interest).

use std::collections::BTreeMap;

use super::MAX_BODIES_PER_STATE_MESSAGE;
use super::body_state::BodyState;
use super::module_state::{ModuleState, encoded_size};

/// A body that stopped changing is still listed this many broadcasts, as a guard against loss.
pub const LISTED_UNCHANGED_BROADCASTS: u32 = 3;
/// Every this-many-th broadcast is a full state (bounds how long a lost update or a removal lasts).
pub const FULL_STATE_EVERY_BROADCASTS: u64 = 30;

/// Byte budget for the bodies and module states of one state message (a datagram holds about 1200;
/// the rest is the message header). A chunk of bodies alone is bounded by their count instead.
pub const MAX_STATE_PAYLOAD_BYTES: usize = 1100;

/// Everything a state message replicates: bodies sorted by name, module states sorted by
/// (entity name, id).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ReplicatedState {
    pub bodies: Vec<BodyState>,
    pub states: Vec<ModuleState>,
}

impl ReplicatedState {
    /// Every entity name it lists (bodies and module states).
    pub fn names(&self) -> std::collections::BTreeSet<String> {
        self.bodies
            .iter()
            .map(|body| body.name.clone())
            .chain(self.states.iter().map(|state| state.entity.clone()))
            .collect()
    }

    /// Every entity name it lists, borrowed.
    pub fn names_ref(&self) -> std::collections::BTreeSet<&str> {
        self.bodies
            .iter()
            .map(|body| body.name.as_str())
            .chain(self.states.iter().map(|state| state.entity.as_str()))
            .collect()
    }
}

/// Cuts a state into message-sized pieces, in order: bodies in groups of
/// [`MAX_BODIES_PER_STATE_MESSAGE`], then module states filling the last piece and further ones up to
/// [`MAX_STATE_PAYLOAD_BYTES`]. There is always at least one piece, so a client hears every tick.
pub fn split_into_chunks(state: ReplicatedState) -> Vec<ReplicatedState> {
    let mut chunks: Vec<ReplicatedState> = state
        .bodies
        .chunks(MAX_BODIES_PER_STATE_MESSAGE)
        .map(|bodies| ReplicatedState {
            bodies: bodies.to_vec(),
            states: Vec::new(),
        })
        .collect();
    let mut last = chunks.pop().unwrap_or_default();
    let mut used: usize = last.bodies.iter().map(encoded_size).sum();
    for item in state.states {
        let size = encoded_size(&item);
        let empty = last.bodies.is_empty() && last.states.is_empty();
        if !empty && used + size > MAX_STATE_PAYLOAD_BYTES {
            chunks.push(std::mem::take(&mut last));
            used = 0;
        }
        used += size;
        last.states.push(item);
    }
    chunks.push(last);
    chunks
}

/// What one client may see of a broadcast, borrowed from the server's one picture of the world
/// (crawler phase 6: the server no longer copies the whole picture per client; with 32 clients and
/// about 1100 module values the copies and the per-client maps took 12 to 18 ms of a 15.6 ms tick).
/// Bodies sorted by name, module states by (entity name, id), like [`ReplicatedState`].
#[derive(Clone, Debug, Default)]
pub struct StateView<'a> {
    pub bodies: Vec<&'a BodyState>,
    pub states: Vec<&'a ModuleState>,
}

impl<'a> StateView<'a> {
    /// All of `state`.
    pub fn of(state: &'a ReplicatedState) -> Self {
        Self {
            bodies: state.bodies.iter().collect(),
            states: state.states.iter().collect(),
        }
    }

    /// An owned copy (what a full broadcast lists).
    pub fn to_owned_state(&self) -> ReplicatedState {
        ReplicatedState {
            bodies: self.bodies.iter().map(|body| (*body).clone()).collect(),
            states: self.states.iter().map(|state| (*state).clone()).collect(),
        }
    }
}

/// The value broadcast last, how many broadcasts it has been unchanged, and the broadcast that
/// listed its key last (to find keys that are gone).
type Remembered<V> = (V, u32, u64);

/// One value of a broadcast against what was remembered of its key: lists it unless it is resting
/// (always when `full`) and updates the memory in place (no copy of an unchanged value). Returns
/// what to remember for a key seen for the first time.
fn remember_value<V: Clone + PartialEq>(
    remembered: Option<&mut Remembered<V>>,
    value: &V,
    broadcast: u64,
    full: bool,
    listed: &mut Vec<V>,
) -> Option<Remembered<V>> {
    let Some(remembered) = remembered else {
        listed.push(value.clone());
        return Some((value.clone(), 0, broadcast));
    };
    if remembered.0 == *value {
        remembered.1 = remembered.1.saturating_add(1);
    } else {
        remembered.0 = value.clone();
        remembered.1 = 0;
    }
    remembered.2 = broadcast;
    if full || remembered.1 <= LISTED_UNCHANGED_BROADCASTS {
        listed.push(value.clone());
    }
    None
}

fn state_key(state: &ModuleState) -> (String, String) {
    (state.entity.clone(), state.id.clone())
}

/// The server half: decides what a broadcast lists.
#[derive(Debug, Default)]
pub struct DeltaEncoder {
    bodies: BTreeMap<String, Remembered<BodyState>>,
    /// By entity name, then state id (looked up by `&str`, without building a key).
    states: BTreeMap<String, BTreeMap<String, Remembered<ModuleState>>>,
    broadcasts: u64,
    force_full: bool,
}

impl DeltaEncoder {
    /// The next broadcast is a full state (a client joined).
    pub fn request_full_state(&mut self) {
        self.force_full = true;
    }

    /// Returns `(full, listed)` for the next broadcast of `state`. A broadcast in which something
    /// disappeared is full, so a removal reaches clients at once.
    pub fn encode(&mut self, state: &ReplicatedState) -> (bool, ReplicatedState) {
        self.encode_view(&StateView::of(state))
    }

    /// [`DeltaEncoder::encode`] of a borrowed view (the server's per-client part of the world).
    pub fn encode_view(&mut self, view: &StateView) -> (bool, ReplicatedState) {
        let full = self.force_full || self.broadcasts.is_multiple_of(FULL_STATE_EVERY_BROADCASTS);
        self.force_full = false;
        let broadcast = self.broadcasts;
        self.broadcasts += 1;
        let mut listed = ReplicatedState::default();
        for body in &view.bodies {
            let remembered = self.bodies.get_mut(body.name.as_str());
            if let Some(new) =
                remember_value(remembered, *body, broadcast, full, &mut listed.bodies)
            {
                self.bodies.insert(body.name.clone(), new);
            }
        }
        for state in &view.states {
            let remembered = self
                .states
                .get_mut(state.entity.as_str())
                .and_then(|ids| ids.get_mut(state.id.as_str()));
            if let Some(new) =
                remember_value(remembered, *state, broadcast, full, &mut listed.states)
            {
                self.states
                    .entry(state.entity.clone())
                    .or_default()
                    .insert(state.id.clone(), new);
            }
        }
        // Keys not listed in this broadcast are gone: forgotten here; a client forgets them at the
        // next full state, which is this one.
        let bodies_before = self.bodies.len();
        self.bodies
            .retain(|_, remembered| remembered.2 == broadcast);
        let mut removed = self.bodies.len() < bodies_before;
        for ids in self.states.values_mut() {
            let before = ids.len();
            ids.retain(|_, remembered| remembered.2 == broadcast);
            removed |= ids.len() < before;
        }
        self.states.retain(|_, ids| !ids.is_empty());
        if removed {
            return (true, view.to_owned_state());
        }
        (full, listed)
    }
}

/// The client half: rebuilds whole states from deltas.
#[derive(Debug, Default)]
pub struct StateAssembler {
    bodies: BTreeMap<String, BodyState>,
    states: BTreeMap<(String, String), ModuleState>,
    has_baseline: bool,
    newest_tick: Option<u64>,
}

impl StateAssembler {
    /// Turns a received state into the whole state, or `None` when it must be discarded (older than
    /// one already used, or a delta before any full state).
    pub fn assemble(
        &mut self,
        tick: u64,
        full: bool,
        listed: ReplicatedState,
    ) -> Option<ReplicatedState> {
        if self.newest_tick.is_some_and(|newest| tick <= newest) {
            return None;
        }
        if full {
            self.bodies.clear();
            self.states.clear();
            self.has_baseline = true;
        } else if !self.has_baseline {
            return None;
        }
        self.newest_tick = Some(tick);
        for body in listed.bodies {
            self.bodies.insert(body.name.clone(), body);
        }
        for state in listed.states {
            self.states.insert(state_key(&state), state);
        }
        // `BTreeMap` iterates in key order, which is the order every state list uses.
        Some(ReplicatedState {
            bodies: self.bodies.values().cloned().collect(),
            states: self.states.values().cloned().collect(),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use bevy::prelude::*;
    use retreat_engine_api::{PhysicsBody, Replicated};

    fn body(name: &str, x: f32) -> BodyState {
        BodyState {
            name: name.to_string(),
            description: PhysicsBody::dynamic_cube(1.0),
            translation: Vec3::new(x, 0.0, 0.0),
            rotation: Quat::IDENTITY,
            linear_velocity: Vec3::ZERO,
            angular_velocity: Vec3::ZERO,
            sleeping: false,
            synced: Replicated::full().kinds.into_iter().collect(),
        }
    }

    fn only(bodies: &[BodyState]) -> ReplicatedState {
        ReplicatedState {
            bodies: bodies.to_vec(),
            states: Vec::new(),
        }
    }

    fn item(entity: &str, value: u8, length: usize) -> ModuleState {
        ModuleState {
            entity: entity.to_string(),
            id: "test.value".to_string(),
            version: 1,
            data: vec![value; length],
        }
    }

    fn names(bodies: &[BodyState]) -> Vec<&str> {
        bodies.iter().map(|body| body.name.as_str()).collect()
    }

    #[test]
    fn a_resting_body_is_listed_a_few_times_then_omitted_until_the_next_full_state() {
        let mut encoder = DeltaEncoder::default();
        let world = [body("a", 0.0), body("b", 1.0)];
        let (full, listed) = encoder.encode(&only(&world));
        assert!(
            full && listed.bodies.len() == 2,
            "the first broadcast is full"
        );
        for _ in 0..LISTED_UNCHANGED_BROADCASTS {
            let (full, listed) = encoder.encode(&only(&world));
            assert!(!full);
            assert_eq!(
                names(&listed.bodies),
                ["a", "b"],
                "still listed while the guard lasts"
            );
        }
        let (full, listed) = encoder.encode(&only(&world));
        assert!(
            !full && listed.bodies.is_empty(),
            "resting bodies are omitted"
        );
        let moved = [body("a", 0.5), body("b", 1.0)];
        let (_, listed) = encoder.encode(&only(&moved));
        assert_eq!(
            names(&listed.bodies),
            ["a"],
            "only the body that changed is listed"
        );
        // Run up to the next full state.
        let mut fulls = 0;
        for _ in 0..FULL_STATE_EVERY_BROADCASTS {
            let (full, listed) = encoder.encode(&only(&moved));
            if full {
                fulls += 1;
                assert_eq!(listed.bodies.len(), 2);
            }
        }
        assert_eq!(fulls, 1);
    }

    #[test]
    fn a_requested_full_state_lists_everything_once() {
        let mut encoder = DeltaEncoder::default();
        let world = [body("a", 0.0)];
        for _ in 0..10 {
            encoder.encode(&only(&world));
        }
        encoder.request_full_state();
        let (full, listed) = encoder.encode(&only(&world));
        assert!(full && listed.bodies.len() == 1);
        let (full, _) = encoder.encode(&only(&world));
        assert!(!full);
    }

    #[test]
    fn the_assembler_fills_omitted_bodies_and_a_full_state_forgets_removed_ones() {
        let mut assembler = StateAssembler::default();
        assert!(
            assembler
                .assemble(1, false, only(&[body("a", 0.0)]))
                .is_none(),
            "a delta before any full state is discarded"
        );
        let whole = assembler
            .assemble(2, true, only(&[body("a", 0.0), body("b", 1.0)]))
            .expect("a full state is always usable");
        assert_eq!(names(&whole.bodies), ["a", "b"]);
        let whole = assembler
            .assemble(3, false, only(&[body("b", 2.0)]))
            .unwrap();
        assert_eq!(
            names(&whole.bodies),
            ["a", "b"],
            "a was omitted: unchanged, not gone"
        );
        assert_eq!(whole.bodies[1].translation.x, 2.0);
        assert!(
            assembler.assemble(3, false, only(&[])).is_none(),
            "a state that is not newer than the last one is discarded"
        );
        let whole = assembler
            .assemble(4, true, only(&[body("b", 2.0)]))
            .unwrap();
        assert_eq!(
            names(&whole.bodies),
            ["b"],
            "a full state removes bodies it does not list"
        );
    }

    #[test]
    fn module_states_are_delta_encoded_and_a_removal_makes_a_full_state() {
        let mut encoder = DeltaEncoder::default();
        let mut assembler = StateAssembler::default();
        let mut world = ReplicatedState {
            bodies: Vec::new(),
            states: vec![item("a", 1, 4), item("b", 2, 4)],
        };
        for tick in 1..=6 {
            let (full, listed) = encoder.encode(&world);
            assert_eq!(assembler.assemble(tick, full, listed).unwrap(), world);
        }
        let (full, listed) = encoder.encode(&world);
        assert!(!full && listed.states.is_empty(), "resting values rest");
        world.states[1] = item("b", 3, 4);
        let (full, listed) = encoder.encode(&world);
        assert!(!full && listed.states == [item("b", 3, 4)]);
        world.states.remove(0);
        let (full, listed) = encoder.encode(&world);
        assert!(full, "a removal is sent at once");
        assert_eq!(assembler.assemble(9, full, listed).unwrap(), world);
    }

    #[test]
    fn chunks_keep_order_and_fit_one_datagram() {
        let state = ReplicatedState {
            bodies: (0..9)
                .map(|index| body(&format!("body_{index}"), 0.0))
                .collect(),
            states: (0..40)
                .map(|index| item(&format!("entity_{index:02}"), 7, 100))
                .collect(),
        };
        let chunks = split_into_chunks(state.clone());
        let mut joined = ReplicatedState::default();
        for chunk in chunks.iter().cloned() {
            let bytes: usize = chunk.bodies.iter().map(encoded_size).sum::<usize>()
                + chunk.states.iter().map(encoded_size).sum::<usize>();
            assert!(
                bytes <= MAX_STATE_PAYLOAD_BYTES,
                "{bytes} bytes in one chunk"
            );
            joined.bodies.extend(chunk.bodies);
            joined.states.extend(chunk.states);
        }
        assert_eq!(joined, state);
        assert!(chunks.len() > 2);
        assert_eq!(
            split_into_chunks(ReplicatedState::default()),
            [ReplicatedState::default()]
        );
    }
}
