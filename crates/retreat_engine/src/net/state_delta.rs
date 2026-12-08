//! Delta encoding of server states with a per-client byte budget (scaling plan S3): the one place
//! that decides which bodies and module values a state message lists, and how a client rebuilds the
//! whole state from it.
//!
//! **Rules (decided 2026-12-08, engine `CLAUDE.md` "Send budget and quantization").**
//! - A value (a body's quantized state or a module value) that equals the one listed last time is
//!   *resting*. It is listed [`LISTED_UNCHANGED_BROADCASTS`] more broadcasts after it stopped
//!   changing (one lost message does not hide it) and then omitted: omitted means unchanged.
//! - Values are grouped by entity name; an entity is listed or held back as a whole.
//! - **Budget.** Each broadcast to a client lists what fits `budget` bytes, in this order: first
//!   what must arrive (everything in a full state; an entity new to the client; the client's own
//!   character and its private entities, `SendContext::must`), then the others by priority, highest
//!   first, stopping at the first that does not fit, but always at least one. What does not fit is
//!   *held back*: its memory is not updated, so it stays changed and is listed by a later broadcast;
//!   values never get lost, only later. A held-back entity's name is in the message's `deferred`
//!   list (as [`name_tag`]), so the client knows its values there are older than the tick.
//! - **Priority** is an accumulator: every broadcast an entity waits, it gains
//!   `1 / (1 + distance / PRIORITY_DISTANCE)` (distance to the client's viewer; 1 without
//!   positions), and listing it resets it to 0. Far entities gain less but keep gaining, so they
//!   are listed later, never never (starvation-free: the top one is always listed).
//! - **Removals are explicit**: a key that left the client's view is in `removed`, repeated
//!   [`LISTED_UNCHANGED_BROADCASTS`] more broadcasts (loss), cancelled if the key comes back.
//! - **Roster.** Every message carries a 32-bit fold of the hashes of every value the client should
//!   hold after it. A client whose own fold differs (it missed every copy of a change or a removal)
//!   asks for a full state (`ClientMessage::Input::full_wanted`). Full states go only to a joining
//!   client and to one that asked; nothing is periodic any more.
//!
//! The client keeps the last listed value of everything ([`StateAssembler`]) and fills omitted ones
//! in from it, so `process_client_states` still compares whole, sorted lists (held-back entities
//! are left out of that comparison). Every client has its own encoder, because each sees a
//! different part of the world (`NetPrivateTo`, interest) and has its own budget use.

use std::collections::{BTreeMap, BTreeSet};

use bevy::prelude::*;
use serde::{Deserialize, Serialize};

use super::MAX_BODIES_PER_STATE_MESSAGE;
use super::body_state::BodyState;
use super::module_state::ModuleState;
use super::quantize::{WireBody, WireBodyShape, WireRotation, dequantize_body, quantize_body};

/// A value that stopped changing is still listed this many broadcasts, as a guard against loss;
/// a removal is repeated as often.
pub const LISTED_UNCHANGED_BROADCASTS: u32 = 3;

/// Byte budget for the bodies, module values and lists of one state message (a datagram holds
/// about 1200; the rest is the message header).
pub const MAX_STATE_PAYLOAD_BYTES: usize = 1100;

/// Bytes of bodies, values and lists one broadcast may send to one client beyond what must arrive
/// (`ServerConfig::send_budget_bytes`). At 32 broadcasts a second, 2400 bytes are at most about
/// 77 KB/s per client plus headers; measured with the Dungeon-Crawler load run (engine `CLAUDE.md`).
pub const DEFAULT_SEND_BUDGET_BYTES: usize = 2400;

/// Most bytes one entry of a message's `deferred` list takes (a `u16` as a postcard varint).
const DEFERRED_TAG_BYTES: usize = 3;

/// Distance (m) at which an entity gains half as much priority per broadcast as one at the viewer.
pub const PRIORITY_DISTANCE: f32 = 10.0;

/// Everything a state message replicates: bodies sorted by name, module states sorted by
/// (entity name, id).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ReplicatedState {
    pub bodies: Vec<BodyState>,
    pub states: Vec<ModuleState>,
}

impl ReplicatedState {
    /// Every entity name it lists (bodies and module states).
    pub fn names(&self) -> BTreeSet<String> {
        self.bodies
            .iter()
            .map(|body| body.name.clone())
            .chain(self.states.iter().map(|state| state.entity.clone()))
            .collect()
    }

    /// Every entity name it lists, borrowed.
    pub fn names_ref(&self) -> BTreeSet<&str> {
        self.bodies
            .iter()
            .map(|body| body.name.as_str())
            .chain(self.states.iter().map(|state| state.entity.as_str()))
            .collect()
    }
}

/// A body as a message lists it: [`WireBody`] whose shape is left out when the client knows it.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct SentBody {
    pub name: String,
    pub shape: Option<WireBodyShape>,
    pub translation: [i32; 3],
    pub rotation: WireRotation,
    pub linear_velocity: [i32; 3],
    pub angular_velocity: [i32; 3],
    pub sleeping: bool,
}

impl SentBody {
    /// `body` as sent, with or without its shape.
    pub fn of(body: &WireBody, with_shape: bool) -> Self {
        Self {
            name: body.name.clone(),
            shape: with_shape.then(|| body.shape.clone()),
            translation: body.translation,
            rotation: body.rotation,
            linear_velocity: body.linear_velocity,
            angular_velocity: body.angular_velocity,
            sleeping: body.sleeping,
        }
    }

    /// The whole body, its shape from the message or else from `known`; `None` without either.
    pub fn complete(self, known: Option<&WireBodyShape>) -> Option<WireBody> {
        let shape = self.shape.or_else(|| known.cloned())?;
        Some(WireBody {
            name: self.name,
            shape,
            translation: self.translation,
            rotation: self.rotation,
            linear_velocity: self.linear_velocity,
            angular_velocity: self.angular_velocity,
            sleeping: self.sleeping,
        })
    }
}

/// A key that left a client's view (see the module docs).
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord, Hash, Serialize, Deserialize)]
pub enum RemovedKey {
    /// The whole entity: its body and every module value.
    Entity(String),
    /// Only the body.
    Body(String),
    /// One module value.
    Value { entity: String, id: String },
}

/// FNV-1a 64 (written out: it must not change between builds or platforms).
fn fnv1a(bytes: &[u8]) -> u64 {
    let mut hash: u64 = 0xcbf2_9ce4_8422_2325;
    for byte in bytes {
        hash ^= u64::from(*byte);
        hash = hash.wrapping_mul(0x0100_0000_01b3);
    }
    hash
}

/// The 16-bit tag of an entity name in a message's `deferred` list. Two names may share a tag; a
/// client then also leaves the other out of one comparison, which is harmless.
pub fn name_tag(name: &str) -> u16 {
    let hash = fnv1a(name.as_bytes());
    (hash ^ (hash >> 16) ^ (hash >> 32) ^ (hash >> 48)) as u16
}

/// The roster as a message carries it.
fn fold_roster(roster: u64) -> u32 {
    (roster ^ (roster >> 32)) as u32
}

/// The postcard bytes of a value (sizes and hashes are measured on them).
fn encoded<T: Serialize>(value: &T) -> Vec<u8> {
    postcard::to_allocvec(value).expect("encoding to a growing Vec cannot run out of room")
}

/// A body of one broadcast, quantized and measured once for every client.
#[derive(Clone, Debug)]
pub struct PreparedBody {
    pub wire: WireBody,
    /// Bytes as sent without its shape, and the shape's own bytes.
    pub size: usize,
    pub shape_size: usize,
    /// Hash of the whole wire body (roster, and what the encoder remembers).
    pub hash: u64,
    /// Hash of its shape (whether a client needs the shape again).
    pub shape_hash: u64,
}

impl PreparedBody {
    pub fn of(body: &BodyState) -> Self {
        let wire = quantize_body(body);
        Self::of_wire(wire)
    }

    fn of_wire(wire: WireBody) -> Self {
        let size = encoded(&SentBody::of(&wire, false)).len();
        let shape = encoded(&wire.shape);
        let hash = fnv1a(&encoded(&wire));
        Self {
            wire,
            size,
            shape_size: shape.len(),
            hash,
            shape_hash: fnv1a(&shape),
        }
    }
}

/// A module value of one broadcast, measured once for every client.
#[derive(Clone, Debug)]
pub struct PreparedValue {
    pub value: ModuleState,
    pub size: usize,
    pub hash: u64,
}

impl PreparedValue {
    pub fn of(value: ModuleState) -> Self {
        let bytes = encoded(&value);
        Self {
            size: bytes.len(),
            hash: fnv1a(&bytes),
            value,
        }
    }
}

/// One broadcast's world, prepared once: bodies sorted by name, values by (entity, id).
#[derive(Clone, Debug, Default)]
pub struct PreparedState {
    pub bodies: Vec<PreparedBody>,
    pub states: Vec<PreparedValue>,
}

impl PreparedState {
    pub fn of(state: &ReplicatedState) -> Self {
        Self {
            bodies: state.bodies.iter().map(PreparedBody::of).collect(),
            states: state
                .states
                .iter()
                .cloned()
                .map(PreparedValue::of)
                .collect(),
        }
    }
}

/// What one client may see of a broadcast, borrowed from the server's one prepared picture
/// (crawler phase 6: copies per client took most of a tick with 32 clients). Sorted like
/// [`PreparedState`].
#[derive(Clone, Debug, Default)]
pub struct StateView<'a> {
    pub bodies: Vec<&'a PreparedBody>,
    pub states: Vec<&'a PreparedValue>,
}

impl<'a> StateView<'a> {
    /// All of `state`.
    pub fn of(state: &'a PreparedState) -> Self {
        Self {
            bodies: state.bodies.iter().collect(),
            states: state.states.iter().collect(),
        }
    }
}

/// How one client's broadcast is chosen (see the module docs).
#[derive(Clone, Debug, Default)]
pub struct SendContext<'a> {
    /// Bytes this broadcast may use (bodies, values and lists).
    pub budget: usize,
    /// Where the client sees from (its character), if anywhere.
    pub viewer: Option<Vec3>,
    /// Entities listed whenever they changed, whatever the budget: the client's own character and
    /// its private entities.
    pub must: BTreeSet<&'a str>,
    /// Where entities are (priority by distance); one without a position counts as near.
    pub positions: Option<&'a BTreeMap<String, Vec3>>,
}

/// What one broadcast to one client lists.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Encoded {
    /// Everything the client should hold is listed; anything else it holds is gone.
    pub full: bool,
    pub bodies: Vec<(SentBody, usize)>,
    pub states: Vec<(ModuleState, usize)>,
    pub removed: Vec<RemovedKey>,
    /// [`name_tag`]s of held-back entities.
    pub deferred: Vec<u16>,
    pub roster: u32,
    /// Bytes of the lists above (what the budget counts).
    pub bytes: usize,
}

impl Encoded {
    /// The listed body states (dequantized), for tests and the server's record.
    pub fn body_names(&self) -> Vec<&str> {
        self.bodies
            .iter()
            .map(|(body, _)| body.name.as_str())
            .collect()
    }

    /// The listed entity names, bodies and values together, sorted.
    pub fn entity_names(&self) -> BTreeSet<&str> {
        self.bodies
            .iter()
            .map(|(body, _)| body.name.as_str())
            .chain(self.states.iter().map(|(value, _)| value.entity.as_str()))
            .collect()
    }
}

/// What the encoder remembers of one key: the hash of the value listed last (and of a body's
/// shape), how many broadcasts it has been unchanged and the broadcast that saw the key last (to
/// find keys that are gone). Values are compared by their 64-bit FNV-1a hash, computed once per
/// broadcast for every client (`PreparedBody`, `PreparedValue`): keeping and comparing a copy of
/// every value per client cost more than the rest of the send (load run, scaling plan S3). Two
/// different values with one hash would hide a change; at 64 bits that is far below anything else
/// that can go wrong, and the roster would still put the client out of step.
#[derive(Clone, Copy, Debug)]
struct Remembered {
    hash: u64,
    shape_hash: u64,
    unchanged: u32,
    seen: u64,
}

/// Why one key is listed in a broadcast.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Need {
    /// The client has nothing of it (or its shape changed: bodies only).
    New,
    Changed,
    /// Unchanged, still in the loss guard.
    Guard,
    /// Resting: omitted.
    Rest,
}

fn need_of(remembered: Option<&Remembered>, hash: u64) -> Need {
    match remembered {
        None => Need::New,
        Some(remembered) if remembered.hash != hash => Need::Changed,
        Some(remembered) if remembered.unchanged < LISTED_UNCHANGED_BROADCASTS => Need::Guard,
        Some(_) => Need::Rest,
    }
}

/// One entity of a view with what its keys need.
struct EntityPlan<'v, 'a> {
    name: &'a str,
    body: Option<(&'v &'a PreparedBody, Need, bool)>,
    values: Vec<(&'v &'a PreparedValue, Need)>,
    /// Bytes if listed.
    cost: usize,
    /// Something of it has to be listed.
    needs: bool,
    /// Something of it is new or changed (not only in the loss guard): held back, the client's
    /// copy is older than the tick.
    changed: bool,
    must: bool,
}

/// The server half: decides what each broadcast to one client lists.
#[derive(Debug, Default)]
pub struct DeltaEncoder {
    bodies: BTreeMap<String, Remembered>,
    /// By entity name, then state id (looked up by `&str`, without building a key).
    states: BTreeMap<String, BTreeMap<String, Remembered>>,
    /// Priority accumulators of entities waiting to be listed.
    priority: BTreeMap<String, f32>,
    /// Removals still to repeat, with how many more broadcasts carry them.
    removals: BTreeMap<RemovedKey, u32>,
    /// XOR of the hashes of every remembered value (what the client should hold).
    roster: u64,
    broadcasts: u64,
    force_full: bool,
}

impl DeltaEncoder {
    /// The next broadcast is a full state (a client asked for one).
    pub fn request_full_state(&mut self) {
        self.force_full = true;
    }

    /// The next broadcast of `view` (module docs). The first broadcast is always full.
    pub fn encode_view(&mut self, view: &StateView, context: &SendContext) -> Encoded {
        let full = self.force_full || self.broadcasts == 0;
        self.force_full = false;
        let broadcast = self.broadcasts;
        self.broadcasts += 1;
        if full {
            self.bodies.clear();
            self.states.clear();
            self.priority.clear();
            self.removals.clear();
            self.roster = 0;
        }
        let plans = self.plan(view, context, full);
        let listed = self.choose(&plans, context, full);
        let mut encoded = Encoded {
            full,
            ..Encoded::default()
        };
        for (plan, listed) in plans.iter().zip(&listed) {
            self.commit(plan, *listed, broadcast, &mut encoded);
        }
        self.forget_gone_keys(broadcast);
        encoded.removed = self.take_removals();
        encoded.roster = fold_roster(self.roster);
        encoded.bytes = encoded.bodies.iter().map(|(_, size)| size).sum::<usize>()
            + encoded.states.iter().map(|(_, size)| size).sum::<usize>()
            + encoded.removed.iter().map(encoded_len).sum::<usize>()
            + encoded.deferred.len() * 3;
        encoded
    }

    /// Every entity of the view with what its keys need and what listing it costs.
    fn plan<'v, 'a>(
        &self,
        view: &'v StateView<'a>,
        context: &SendContext,
        full: bool,
    ) -> Vec<EntityPlan<'v, 'a>> {
        let mut plans: Vec<EntityPlan> = Vec::new();
        let mut bodies = view.bodies.iter().peekable();
        let mut values = view.states.iter().peekable();
        loop {
            // The next entity name in order across both sorted lists.
            let name = match (bodies.peek(), values.peek()) {
                (None, None) => break,
                (Some(body), None) => body.wire.name.as_str(),
                (None, Some(value)) => value.value.entity.as_str(),
                (Some(body), Some(value)) => {
                    body.wire.name.as_str().min(value.value.entity.as_str())
                }
            };
            let body = bodies.next_if(|body| body.wire.name == name).map(|body| {
                let remembered = self.bodies.get(name);
                let need = need_of(remembered, body.hash);
                let with_shape = full
                    || remembered.is_none_or(|remembered| remembered.shape_hash != body.shape_hash);
                let need = if full { Need::New } else { need };
                (body, need, with_shape)
            });
            let remembered_values = self.states.get(name);
            let mut entity_values = Vec::new();
            while let Some(value) = values.next_if(|value| value.value.entity == name) {
                let remembered = remembered_values.and_then(|ids| ids.get(value.value.id.as_str()));
                let need = if full {
                    Need::New
                } else {
                    need_of(remembered, value.hash)
                };
                entity_values.push((value, need));
            }
            let mut cost = 0;
            let mut needs = false;
            let fresh = |need: &Need| matches!(need, Need::New | Need::Changed);
            let changed = body.as_ref().is_some_and(|(_, need, _)| fresh(need))
                || entity_values.iter().any(|(_, need)| fresh(need));
            if let Some((body, need, with_shape)) = &body
                && *need != Need::Rest
            {
                needs = true;
                cost += body.size + if *with_shape { body.shape_size } else { 0 };
            }
            for (value, need) in &entity_values {
                if *need != Need::Rest {
                    needs = true;
                    cost += value.size;
                }
            }
            let new = !self.bodies.contains_key(name) && !self.states.contains_key(name);
            plans.push(EntityPlan {
                name,
                body,
                values: entity_values,
                cost,
                needs,
                changed,
                must: full || new || context.must.contains(name),
            });
        }
        plans
    }

    /// Which entities this broadcast lists (module docs: musts, then priority within the budget).
    fn choose(&mut self, plans: &[EntityPlan], context: &SendContext, full: bool) -> Vec<bool> {
        let mut listed = vec![false; plans.len()];
        let mut used: usize = self.removals.keys().map(encoded_len).sum();
        let mut waiting: Vec<(usize, f32)> = Vec::new();
        for (index, plan) in plans.iter().enumerate() {
            if !plan.needs {
                continue;
            }
            if plan.must || full {
                listed[index] = true;
                used += plan.cost;
                continue;
            }
            let gain = priority_gain(context, plan.name);
            // Looked up before inserting: no new `String` key per waiting entity per broadcast.
            let priority = match self.priority.get_mut(plan.name) {
                Some(priority) => {
                    *priority += gain;
                    *priority
                }
                None => {
                    self.priority.insert(plan.name.to_string(), gain);
                    gain
                }
            };
            waiting.push((index, priority));
        }
        // Every changed entity that waits costs its tag in `deferred` unless it is listed, so the
        // tags are counted first and given back as entities are listed.
        let tag_cost = |index: usize| {
            if plans[index].changed {
                DEFERRED_TAG_BYTES
            } else {
                0
            }
        };
        used += waiting
            .iter()
            .map(|(index, _)| tag_cost(*index))
            .sum::<usize>();
        // Highest priority first; equal ones by name (the plans are in name order).
        waiting.sort_by(|(a, pa), (b, pb)| pb.total_cmp(pa).then(a.cmp(b)));
        for (rank, (index, _)) in waiting.iter().enumerate() {
            let cost = plans[*index].cost;
            let after = (used + cost).saturating_sub(tag_cost(*index));
            if rank > 0 && after > context.budget {
                break;
            }
            listed[*index] = true;
            used = after;
        }
        listed
    }

    /// Lists a chosen entity and remembers what was listed; leaves a held-back one changed.
    fn commit(&mut self, plan: &EntityPlan, listed: bool, broadcast: u64, encoded: &mut Encoded) {
        // Removal keys are only built while removals are pending (rare): a new string per listed
        // entity and value every broadcast was a cost of its own.
        let removals_pending = !self.removals.is_empty();
        if listed {
            self.priority.remove(plan.name);
            if removals_pending {
                self.removals
                    .remove(&RemovedKey::Entity(plan.name.to_string()));
            }
        } else if plan.changed {
            encoded.deferred.push(name_tag(plan.name));
        }
        if let Some((body, need, with_shape)) = plan.body {
            let name = &body.wire.name;
            if listed && need != Need::Rest {
                let size = body.size + if with_shape { body.shape_size } else { 0 };
                encoded
                    .bodies
                    .push((SentBody::of(&body.wire, with_shape), size));
                if removals_pending {
                    self.removals.remove(&RemovedKey::Body(name.clone()));
                }
            }
            let slot = self.bodies.get_mut(name.as_str());
            let step = Step {
                need,
                listed,
                broadcast,
                hash: body.hash,
            };
            if let Some(new) = remember(slot, step, body.shape_hash, &mut self.roster) {
                self.bodies.insert(name.clone(), new);
            }
        }
        for (prepared, need) in &plan.values {
            let value = &prepared.value;
            if listed && *need != Need::Rest {
                encoded.states.push((value.clone(), prepared.size));
                if removals_pending {
                    self.removals.remove(&RemovedKey::Value {
                        entity: value.entity.clone(),
                        id: value.id.clone(),
                    });
                }
            }
            let slot = self
                .states
                .get_mut(value.entity.as_str())
                .and_then(|ids| ids.get_mut(value.id.as_str()));
            let step = Step {
                need: *need,
                listed,
                broadcast,
                hash: prepared.hash,
            };
            if let Some(new) = remember(slot, step, 0, &mut self.roster) {
                self.states
                    .entry(value.entity.clone())
                    .or_default()
                    .insert(value.id.clone(), new);
            }
        }
    }

    /// Forgets keys this broadcast did not see and queues their removals.
    fn forget_gone_keys(&mut self, broadcast: u64) {
        let mut gone: Vec<RemovedKey> = Vec::new();
        let roster = &mut self.roster;
        self.bodies.retain(|name, remembered| {
            let keep = remembered.seen == broadcast;
            if !keep {
                *roster ^= remembered.hash;
                gone.push(RemovedKey::Body(name.clone()));
            }
            keep
        });
        for (entity, ids) in &mut self.states {
            ids.retain(|id, remembered| {
                let keep = remembered.seen == broadcast;
                if !keep {
                    *roster ^= remembered.hash;
                    gone.push(RemovedKey::Value {
                        entity: entity.clone(),
                        id: id.clone(),
                    });
                }
                keep
            });
        }
        self.states.retain(|_, ids| !ids.is_empty());
        // An entity with nothing left is removed as a whole (one name instead of one per key).
        let mut whole: BTreeSet<String> = BTreeSet::new();
        for key in &gone {
            let name = match key {
                RemovedKey::Body(name) | RemovedKey::Value { entity: name, .. } => name,
                RemovedKey::Entity(name) => name,
            };
            if !self.bodies.contains_key(name) && !self.states.contains_key(name) {
                whole.insert(name.clone());
            }
        }
        self.priority
            .retain(|name, _| self.bodies.contains_key(name) || self.states.contains_key(name));
        for key in gone {
            let key = match &key {
                RemovedKey::Body(name) | RemovedKey::Value { entity: name, .. }
                    if whole.contains(name) =>
                {
                    RemovedKey::Entity(name.clone())
                }
                _ => key,
            };
            self.removals.insert(key, LISTED_UNCHANGED_BROADCASTS + 1);
        }
    }

    /// The removals this broadcast carries (each counted down once).
    fn take_removals(&mut self) -> Vec<RemovedKey> {
        let keys: Vec<RemovedKey> = self.removals.keys().cloned().collect();
        self.removals.retain(|_, left| {
            *left -= 1;
            *left > 0
        });
        keys
    }
}

/// One key's part in one broadcast.
#[derive(Clone, Copy)]
struct Step {
    need: Need,
    listed: bool,
    broadcast: u64,
    hash: u64,
}

/// Updates the memory of one key after a broadcast (`slot` is what was remembered) and the roster;
/// returns the memory of a key listed for the first time. A held-back key keeps its old value, so
/// it is still "changed" next time.
fn remember(
    slot: Option<&mut Remembered>,
    step: Step,
    shape_hash: u64,
    roster: &mut u64,
) -> Option<Remembered> {
    let Some(slot) = slot else {
        if !step.listed {
            return None;
        }
        *roster ^= step.hash;
        return Some(Remembered {
            hash: step.hash,
            shape_hash,
            unchanged: 0,
            seen: step.broadcast,
        });
    };
    slot.seen = step.broadcast;
    match step.need {
        Need::Rest => slot.unchanged = slot.unchanged.saturating_add(1),
        Need::Guard if step.listed => slot.unchanged = slot.unchanged.saturating_add(1),
        Need::Changed | Need::New if step.listed => {
            *roster ^= slot.hash ^ step.hash;
            slot.hash = step.hash;
            slot.shape_hash = shape_hash;
            slot.unchanged = 0;
        }
        _ => {}
    }
    None
}

fn encoded_len<T: Serialize>(value: &T) -> usize {
    encoded(value).len()
}

/// What an entity gains each broadcast it waits (module docs).
fn priority_gain(context: &SendContext, name: &str) -> f32 {
    let position = context.positions.and_then(|positions| positions.get(name));
    match (context.viewer, position) {
        (Some(viewer), Some(position)) => {
            1.0 / (1.0 + viewer.distance(*position) / PRIORITY_DISTANCE)
        }
        _ => 1.0,
    }
}

/// One message's part of an encoded broadcast.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct StateChunk {
    pub bodies: Vec<SentBody>,
    pub states: Vec<ModuleState>,
    pub removed: Vec<RemovedKey>,
    pub deferred: Vec<u16>,
}

/// Cuts an encoded broadcast into message-sized pieces, in order: the first carries the removals
/// and the held-back tags, then bodies (at most [`MAX_BODIES_PER_STATE_MESSAGE`] each) and module
/// values up to [`MAX_STATE_PAYLOAD_BYTES`]. There is always at least one piece, so a client hears
/// every tick.
pub fn split_into_chunks(encoded: Encoded) -> Vec<StateChunk> {
    let mut chunks = Vec::new();
    let mut current = StateChunk {
        removed: encoded.removed,
        deferred: encoded.deferred,
        ..StateChunk::default()
    };
    let mut used: usize =
        current.removed.iter().map(encoded_len).sum::<usize>() + current.deferred.len() * 3;
    for (body, size) in encoded.bodies {
        let empty = current.bodies.is_empty() && current.states.is_empty();
        if !empty
            && (used + size > MAX_STATE_PAYLOAD_BYTES
                || current.bodies.len() >= MAX_BODIES_PER_STATE_MESSAGE)
        {
            chunks.push(std::mem::take(&mut current));
            used = 0;
        }
        used += size;
        current.bodies.push(body);
    }
    for (value, size) in encoded.states {
        let empty = current.bodies.is_empty() && current.states.is_empty();
        if !empty && used + size > MAX_STATE_PAYLOAD_BYTES {
            chunks.push(std::mem::take(&mut current));
            used = 0;
        }
        used += size;
        current.states.push(value);
    }
    chunks.push(current);
    chunks
}

/// One received broadcast, every chunk joined.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ReceivedState {
    pub tick: u64,
    pub full: bool,
    pub roster: u32,
    pub bodies: Vec<SentBody>,
    pub states: Vec<ModuleState>,
    pub removed: Vec<RemovedKey>,
    pub deferred: Vec<u16>,
}

/// A whole state rebuilt by the client.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Assembled {
    pub state: ReplicatedState,
    /// Entities whose values are older than the tick (held back by the server's budget).
    pub stale: BTreeSet<String>,
    /// The client holds exactly what the server says it should (roster); false asks for a full
    /// state.
    pub in_step: bool,
}

/// The client half: rebuilds whole states from what the server lists.
#[derive(Debug, Default)]
pub struct StateAssembler {
    bodies: BTreeMap<String, (WireBody, BodyState, u64)>,
    states: BTreeMap<(String, String), (ModuleState, u64)>,
    roster: u64,
    has_baseline: bool,
    newest_tick: Option<u64>,
}

impl StateAssembler {
    /// A full state has arrived (deltas before it are discarded: the client must ask for one).
    pub fn has_baseline(&self) -> bool {
        self.has_baseline
    }

    /// Turns a received broadcast into the whole state, or `None` when it must be discarded (not
    /// newer than one already used, or a delta before any full state).
    pub fn assemble(&mut self, received: ReceivedState) -> Option<Assembled> {
        if self
            .newest_tick
            .is_some_and(|newest| received.tick <= newest)
        {
            return None;
        }
        if received.full {
            self.bodies.clear();
            self.states.clear();
            self.roster = 0;
            self.has_baseline = true;
        } else if !self.has_baseline {
            return None;
        }
        self.newest_tick = Some(received.tick);
        for key in &received.removed {
            self.remove(key);
        }
        let mut complete = true;
        for sent in received.bodies {
            let known = self
                .bodies
                .get(&sent.name)
                .map(|(wire, ..)| wire.shape.clone());
            let Some(wire) = sent.complete(known.as_ref()) else {
                complete = false;
                continue;
            };
            let hash = fnv1a(&encoded(&wire));
            let state = dequantize_body(&wire);
            if let Some((_, _, old)) = self.bodies.insert(wire.name.clone(), (wire, state, hash)) {
                self.roster ^= old;
            }
            self.roster ^= hash;
        }
        for value in received.states {
            let hash = fnv1a(&encoded(&value));
            let key = (value.entity.clone(), value.id.clone());
            if let Some((_, old)) = self.states.insert(key, (value, hash)) {
                self.roster ^= old;
            }
            self.roster ^= hash;
        }
        let mut stale = BTreeSet::new();
        if !received.deferred.is_empty() {
            let tags: BTreeSet<u16> = received.deferred.iter().copied().collect();
            let names = self
                .bodies
                .keys()
                .chain(self.states.keys().map(|(entity, _)| entity));
            for name in names {
                if tags.contains(&name_tag(name)) {
                    stale.insert(name.clone());
                }
            }
        }
        // `BTreeMap` iterates in key order, which is the order every state list uses.
        Some(Assembled {
            state: ReplicatedState {
                bodies: self
                    .bodies
                    .values()
                    .map(|(_, state, _)| state.clone())
                    .collect(),
                states: self
                    .states
                    .values()
                    .map(|(value, _)| value.clone())
                    .collect(),
            },
            stale,
            in_step: complete && fold_roster(self.roster) == received.roster,
        })
    }

    fn remove(&mut self, key: &RemovedKey) {
        match key {
            RemovedKey::Body(name) => {
                if let Some((_, _, hash)) = self.bodies.remove(name) {
                    self.roster ^= hash;
                }
            }
            RemovedKey::Value { entity, id } => {
                if let Some((_, hash)) = self.states.remove(&(entity.clone(), id.clone())) {
                    self.roster ^= hash;
                }
            }
            RemovedKey::Entity(name) => {
                if let Some((_, _, hash)) = self.bodies.remove(name) {
                    self.roster ^= hash;
                }
                let keys: Vec<(String, String)> = self
                    .states
                    .range((name.clone(), String::new())..)
                    .take_while(|((entity, _), _)| entity == name)
                    .map(|(key, _)| key.clone())
                    .collect();
                for key in keys {
                    if let Some((_, hash)) = self.states.remove(&key) {
                        self.roster ^= hash;
                    }
                }
            }
        }
    }
}

#[cfg(test)]
mod tests;
