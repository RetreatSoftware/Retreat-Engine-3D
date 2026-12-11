//! The predicting client, as a resource plus systems inside the simulation's own `World`.
//!
//! [`install_client`] adds a [`NetClient`] resource, a transport (non-send) and:
//! - `client_before_tick` (`FixedFirst`): reads the transport (the handshake and server states), and runs
//!   the command lines the player queued with [`NetClient::queue_input`] (during a replay: the lines
//!   recorded for that tick);
//! - `client_after_tick` (`FixedLast`): counts the tick, records the history (physics snapshot, body
//!   states, inputs) and sends the tick's input to the server (not during a replay);
//! - [`process_client_states`] (before the fixed loop of each frame): compares server states with the
//!   client's own history and, on a mismatch, rewinds, applies the server's state and replays the inputs.
//!   It runs outside `FixedMain` because a replay runs `FixedMain` itself.
//!
//! **Join.** The client sends `Hello { nonce, token }` every [`HELLO_RESEND_TICKS`] ticks until the server's
//! `Welcome` arrives, measures the round trip in ticks and starts simulating at
//! `welcome.tick + round trip + margin_ticks`: where the server will be when the client's inputs arrive,
//! plus a margin for jitter (negative margins make inputs late on purpose, in tests).

use std::collections::{BTreeMap, BTreeSet};
use std::time::Duration;

use bevy::app::{FixedFirst, FixedLast, RunFixedMainLoop, RunFixedMainLoopSystems};
use bevy::prelude::*;
use retreat_engine_api::{
    NetClientIdentity, NetCommandSender, NetInputQueue, NetInputTick, NetLocalClient, NetReplaying,
    NetStateRegistry, NetViewTick, PREDICTION_REORDER_TICKS, PhysicsBody, PredictedSpawn,
    Replicated, RetiredEntity, run_command_line,
};

use super::body_state::{
    BodyState, apply_body_states, read_replicated_body_states, snap_replicated_bodies_to_wire_steps,
};
use super::input_resend::UnacknowledgedInputs;
use super::lag_compensation::{
    CLIENT_HISTORY_TICKS, PoseHistory, ViewClock, advance_view, net_poses_in,
};
use super::module_state::{
    ModuleState, apply_driven_module_states, apply_module_states, module_state_lists_match,
    read_module_states, replace_stand_in, server_driven_names,
};
use super::state_delta::{ReceivedState, ReplicatedState, StateAssembler, StateChunk};
use super::tick_pacing::{ClientPacing, TimingReport};
use super::transport::{ClientEvent, ClientTransport};
use super::wire;
use super::{ClientMessage, MAX_HISTORY_TICKS, ServerMessage, simulate_tick, state_lists_match};
use crate::net_pose::sync_net_poses;
use crate::physics::{spawn_body_from_description, sync_body_readouts};
use crate::physics_snapshot::{PhysicsSnapshot, capture_physics, restore_physics};
use crate::render_smoothing::{absorb_correction, poses_before_correction};
use crate::retired_bodies::revive_retired_entities;

/// A partly received state is kept for this many ticks while newer ones arrive.
const PARTIAL_STATE_TICKS: u64 = 64;

/// A client out of step (`state_delta.rs`, roster) repeats its full-state request this often
/// (client ticks) until a full state arrives: the one the server sent may have been lost.
pub const FULL_REQUEST_RETRY_TICKS: u64 = 32;

/// The longest frame a client simulates in full.
pub const CLIENT_MAX_FRAME_TIME: Duration = Duration::from_secs(1);

/// Most received states a client keeps waiting for its clock to reach them (see
/// `process_client_states`).
pub const MAX_WAITING_STATES: usize = 64;

/// A client repeats its `Hello` this often while it waits for a `Welcome`.
pub const HELLO_RESEND_TICKS: u64 = 16;

/// How the client behaves.
#[derive(Clone, Debug)]
pub struct ClientConfig {
    /// Ticks added to the measured round trip when choosing how far ahead of the server to run.
    pub margin_ticks: i64,
    /// Identifies this `Hello` (the server echoes it).
    pub nonce: u32,
    /// Sent in the `Hello` for the server's identity check (`None` when the platform gave none).
    pub token: Option<String>,
}

/// Where a client is in joining.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ClientPhase {
    /// Waiting for a `Welcome`.
    Connecting,
    /// Simulating and sending input.
    Running,
}

/// What a client did about server states.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ClientStats {
    /// Server states checked against the prediction (at most one a frame).
    pub states_received: u64,
    /// Whole states not checked because a newer one was ready in the same frame.
    pub states_superseded: u64,
    /// States that matched the prediction.
    pub states_matching: u64,
    /// Rollbacks and replays done.
    pub corrections: u64,
    /// States dropped because the client had no history for their tick.
    pub states_without_history: u64,
    /// Corrections that could not restore (a body was despawned inside the window).
    pub refused_rollbacks: u64,
    /// Ticks replayed in all corrections.
    pub replayed_ticks: u64,
    /// Bytes of every datagram received from the server.
    pub bytes_received: u64,
    /// Bytes of every datagram sent to the server.
    pub bytes_sent: u64,
    /// Extra ticks run because inputs were arriving late.
    pub catch_up_ticks: u64,
    /// Times the tick number jumped because the client was hopelessly behind.
    pub resyncs: u64,
    /// The server's last report: how many ticks this client's earliest input waited there before
    /// it ran (negative: it arrived late). `None` before the first report.
    pub input_wait_ticks: Option<i64>,
    /// Module state values from the server that this client cannot use (type not registered,
    /// another version or damaged): the server and client builds differ.
    pub unusable_module_states: u64,
    /// Entities held back by the server's send budget, summed over the states used (their values
    /// in those states were older than the tick; scaling plan S3).
    pub stale_entities: u64,
    /// Full states asked for because the client fell out of step (lost every copy of a change).
    pub full_requests: u64,
}

/// One tick of a client's history.
struct HistoryEntry {
    /// Physics state after the client simulated this tick; `None` on a client that takes the
    /// server's values (`NetClient::takes_server_values`): it never rewinds, and a copy of the whole
    /// physics world every tick (every static map piece included) was most of a bot's tick
    /// (decided 2026-12-02, Dungeon-Crawler's mines in all twelve gate slots).
    snapshot: Option<PhysicsSnapshot>,
    /// Replicated bodies and module states after this tick.
    state: ReplicatedState,
    /// The command lines the client ran just before this tick.
    inputs: Vec<String>,
}

/// The client's networking state.
#[derive(Resource)]
pub struct NetClient {
    pub id: u32,
    pub phase: ClientPhase,
    /// The tick this client has simulated up to (it runs ahead of the server).
    pub tick: u64,
    history: BTreeMap<u64, HistoryEntry>,
    pub stats: ClientStats,
    /// Lines that failed on this client (a prediction that the rules refuse).
    pub rejected_lines: Vec<String>,
    /// Inputs sent but not yet acknowledged by the server, repeated in every message
    /// (`input_resend.rs`).
    pub unacknowledged: UnacknowledgedInputs,
    /// Takes every value the server sends as it arrives, as for `NetServerDriven` entities, and
    /// never compares, corrects or replays (crawler phase 6: bot clients, `--bots`). A predicting
    /// client replays several ticks on every correction; 32 bots on one PC each replaying for 31
    /// other walking players fell ten times behind real time. A bot still sends the same inputs a
    /// player's client does; only its own picture of the world is the server's, a round trip late.
    pub takes_server_values: bool,
    nonce: u32,
    token: Option<String>,
    margin_ticks: i64,
    /// Ticks seen so far (the clock before the client has a tick of its own).
    steps: u64,
    hello_first_sent_at: Option<u64>,
    /// The round trip measured at the handshake, in ticks.
    pub measured_round_trip: Option<u64>,
    pub undecodable_packets: u64,
    /// Lines the player made, run at the start of the next tick.
    pending_inputs: Vec<String>,
    /// The lines run in the tick being simulated (recorded into the history).
    current_inputs: Vec<String>,
    /// True while a correction replays ticks.
    replaying: bool,
    /// True while pacing runs an extra tick.
    catching_up: bool,
    replay_lines: Vec<String>,
    /// Server states received and not processed yet: (tick, input tick run, state, entities the
    /// server held back in it).
    pending_states: Vec<(u64, u64, ReplicatedState, BTreeSet<String>)>,
    /// Whole states received since the last tick, with their held-back entities, for the pose
    /// history.
    received: Vec<(u64, ReplicatedState, BTreeSet<String>)>,
    /// State chunks of ticks that are not complete yet: tick -> chunks received so far (by index).
    partial_states: BTreeMap<u64, Vec<Option<StateChunk>>>,
    /// Rebuilds whole states from the deltas the server sends.
    assembler: StateAssembler,
    /// Complete states discarded because they were not usable (a delta before any full state, or
    /// not newer than the last one used).
    pub states_discarded: u64,
    /// Whether each partial tick is a full state and its roster (the same on every chunk of a tick).
    partial_meta: BTreeMap<u64, (bool, u32)>,
    /// The full state this client asks for (sent in every `Input`; 0: none). Set when an assembled
    /// state is out of step, raised every `FULL_REQUEST_RETRY_TICKS` while it stays so, cleared by
    /// a state in step.
    pub full_wanted: u64,
    /// `steps` when `full_wanted` was last raised.
    full_asked_at: u64,
    /// The newest tick of an assembled state.
    newest_state_tick: u64,
    /// The transport reported `Connected`. Hellos (and the round-trip clock) start only then.
    connected: bool,
    /// Keeps the lead over the server right (see `tick_pacing.rs`).
    pub pacing: ClientPacing,
    /// The newest timing report not applied yet. Reports are applied once per frame, the newest
    /// only: a slow frame delivers several, and the older ones describe a lead already gone.
    latest_report: Option<TimingReport>,
}

impl NetClient {
    /// Queues a command line the player makes; it runs at the start of the next tick and is sent to
    /// the server. Lines queued before the client has joined are dropped when it joins.
    pub fn queue_input(&mut self, line: impl Into<String>) {
        self.pending_inputs.push(line.into());
    }

    /// Body states this client had after `tick`, if still in its history.
    pub fn states_at(&self, tick: u64) -> Option<&[BodyState]> {
        self.history
            .get(&tick)
            .map(|entry| entry.state.bodies.as_slice())
    }

    /// Module states this client had after `tick`, if still in its history.
    pub fn module_states_at(&self, tick: u64) -> Option<&[ModuleState]> {
        self.history
            .get(&tick)
            .map(|entry| entry.state.states.as_slice())
    }

    /// Collects one chunk of a state; when every chunk of the tick has arrived, the whole state
    /// (chunks in order, so still sorted by name) becomes ready for `process_client_states`.
    #[allow(clippy::too_many_arguments)]
    fn add_state_chunk(
        &mut self,
        tick: u64,
        input_tick: u64,
        full: bool,
        roster: u32,
        chunk: u16,
        chunks: u16,
        piece: StateChunk,
    ) {
        let (chunk, chunks) = (usize::from(chunk), usize::from(chunks));
        if chunks == 0 || chunk >= chunks {
            self.undecodable_packets += 1;
            return;
        }
        let slots = self
            .partial_states
            .entry(tick)
            .or_insert_with(|| vec![None; chunks]);
        if slots.len() != chunks {
            self.undecodable_packets += 1;
            return;
        }
        slots[chunk] = Some(piece);
        if slots.iter().all(Option::is_some) {
            let (full, roster) = self.partial_meta.remove(&tick).unwrap_or((full, roster));
            let mut received = ReceivedState {
                tick,
                full,
                roster,
                ..ReceivedState::default()
            };
            for piece in self
                .partial_states
                .remove(&tick)
                .into_iter()
                .flatten()
                .flatten()
            {
                received.bodies.extend(piece.bodies);
                received.states.extend(piece.states);
                received.removed.extend(piece.removed);
                received.deferred.extend(piece.deferred);
            }
            match self.assembler.assemble(received) {
                Some(assembled) => {
                    self.newest_state_tick = self.newest_state_tick.max(tick);
                    self.note_step(assembled.in_step, tick);
                    self.stats.stale_entities += assembled.stale.len() as u64;
                    self.received
                        .push((tick, assembled.state.clone(), assembled.stale.clone()));
                    self.pending_states
                        .push((tick, input_tick, assembled.state, assembled.stale));
                }
                None => {
                    self.states_discarded += 1;
                    // The join's full state was lost: without asking, every later delta would be
                    // discarded for good (there are no periodic full states).
                    if !self.assembler.has_baseline() {
                        self.note_step(false, tick);
                    }
                }
            }
        } else {
            self.partial_meta.insert(tick, (full, roster));
        }
        // A tick whose chunks never all arrive is dropped once newer ticks are being assembled.
        let newest = self
            .partial_states
            .keys()
            .next_back()
            .copied()
            .unwrap_or(tick);
        self.partial_states
            .retain(|old, _| newest.saturating_sub(*old) <= PARTIAL_STATE_TICKS);
        self.partial_meta
            .retain(|old, _| newest.saturating_sub(*old) <= PARTIAL_STATE_TICKS);
    }

    /// Asks for a full state when an assembled state is out of step (it missed every copy of a
    /// change or removal, `state_delta.rs` roster), and stops asking once one is in step.
    fn note_step(&mut self, in_step: bool, tick: u64) {
        if in_step {
            self.full_wanted = 0;
        } else if self.full_wanted == 0 {
            self.full_wanted = tick.max(1);
            self.full_asked_at = self.steps;
            self.stats.full_requests += 1;
        }
    }

    /// Raises an unanswered full-state request (the full state may have been lost); the server
    /// answers each new value once.
    fn repeat_full_request(&mut self) {
        if self.full_wanted != 0
            && self.steps.saturating_sub(self.full_asked_at) >= FULL_REQUEST_RETRY_TICKS
        {
            self.full_wanted = (self.full_wanted + 1).max(self.newest_state_tick);
            self.full_asked_at = self.steps;
            self.stats.full_requests += 1;
        }
    }

    /// Starts counting at `tick` on joining: lines queued before the join are dropped (see
    /// [`NetClient::queue_input`]).
    fn start_at(&mut self, tick: u64) {
        self.tick = tick;
        self.history.clear();
        self.pending_inputs.clear();
    }

    /// Jumps the tick number forward when hopelessly behind (`tick_pacing.rs`). The player's
    /// queued lines are kept and run in the next tick: they were made after the join (before
    /// 2026-11-29 a jump dropped them, e.g. a scripted swing sent just before it).
    fn jump_to(&mut self, tick: u64) {
        self.tick = tick;
        self.history.clear();
    }
}

struct ClientTransportBox(Box<dyn ClientTransport>);

/// Closes this process's client connection, if it is a network client (`quit`): the server hears
/// the leave at once instead of after its idle timeout.
pub(crate) fn close_client_connection(world: &mut World) {
    if let Some(mut transport) = world.remove_non_send::<ClientTransportBox>() {
        transport.0.close();
        world.insert_non_send(transport);
    }
}

/// Adds the client to `app`: the resource, the transport, the tick systems and the per-frame
/// correction.
pub fn install_client(
    app: &mut App,
    config: ClientConfig,
    mut transport: impl ClientTransport + 'static,
) {
    // A game that does not wait for a login token connects at once, as before deferred transports
    // existed (the connection is made while the app starts, which can take long on a slow GPU).
    let ready = app
        .world()
        .get_resource::<NetClientIdentity>()
        .is_none_or(NetClientIdentity::ready);
    if ready {
        transport.start();
    }
    app.init_resource::<NetInputQueue>();
    app.init_resource::<NetStateRegistry>();
    app.init_resource::<NetLocalClient>();
    app.init_resource::<NetReplaying>();
    app.init_resource::<NetViewTick>();
    app.init_resource::<PoseHistory>();
    app.init_resource::<ViewClock>();
    app.world_mut().resource_mut::<NetInputQueue>().accepting = true;
    // A client decides nothing that is saved (crawler plan CE1).
    crate::records::remove_record_store_on_client(app);
    // A slow frame must not lose simulated time (Bevy caps a frame at 250 ms by default): a
    // client that ticks slower than the server falls behind it.
    if let Some(mut clock) = app.world_mut().get_resource_mut::<Time<Virtual>>() {
        clock.set_max_delta(CLIENT_MAX_FRAME_TIME);
    }
    app.insert_resource(NetClient {
        id: 0,
        phase: ClientPhase::Connecting,
        tick: 0,
        history: BTreeMap::new(),
        stats: ClientStats::default(),
        rejected_lines: Vec::new(),
        nonce: config.nonce,
        token: config.token,
        margin_ticks: config.margin_ticks,
        steps: 0,
        hello_first_sent_at: None,
        measured_round_trip: None,
        undecodable_packets: 0,
        pending_inputs: Vec::new(),
        current_inputs: Vec::new(),
        unacknowledged: UnacknowledgedInputs::default(),
        takes_server_values: false,
        replaying: false,
        catching_up: false,
        replay_lines: Vec::new(),
        pending_states: Vec::new(),
        received: Vec::new(),
        partial_states: BTreeMap::new(),
        assembler: StateAssembler::default(),
        states_discarded: 0,
        partial_meta: BTreeMap::new(),
        full_wanted: 0,
        full_asked_at: 0,
        newest_state_tick: 0,
        connected: false,
        pacing: ClientPacing::default(),
        latest_report: None,
    })
    .insert_non_send(ClientTransportBox(Box::new(transport)))
    .add_systems(FixedFirst, client_before_tick)
    .add_systems(FixedLast, client_after_tick)
    .add_systems(
        RunFixedMainLoop,
        process_client_states.in_set(RunFixedMainLoopSystems::BeforeFixedMainLoop),
    );
}

/// Reads the transport and sends the handshake. Runs once per live tick (not during replays).
fn pump_transport(world: &mut World) {
    let Some(mut transport) = world.remove_non_send::<ClientTransportBox>() else {
        return;
    };
    let mut joined_as = None;
    // The hello carries the token the game set (a login name); a game that waits for one says
    // hello only once it is there.
    let identity = world
        .get_resource::<NetClientIdentity>()
        .cloned()
        .unwrap_or_default();
    let mut client = world.resource_mut::<NetClient>();
    // A transport made not to connect at once connects when the client may say hello.
    if client.phase == ClientPhase::Connecting && identity.ready() {
        transport.0.start();
    }
    for event in transport.0.poll() {
        let bytes = match event {
            ClientEvent::Packet(bytes) => bytes,
            ClientEvent::Connected => {
                client.connected = true;
                continue;
            }
            ClientEvent::Disconnected(_) => continue,
        };
        client.stats.bytes_received += bytes.len() as u64;
        match wire::decode_server_message(&bytes) {
            Ok(ServerMessage::Welcome {
                nonce,
                client_id,
                tick,
            }) => {
                if client.phase == ClientPhase::Connecting && nonce == client.nonce {
                    let sent_at = client.hello_first_sent_at.unwrap_or(client.steps);
                    let round_trip = client.steps.saturating_sub(sent_at);
                    client.measured_round_trip = Some(round_trip);
                    let start = (tick as i64 + round_trip as i64 + client.margin_ticks).max(0);
                    client.id = client_id;
                    client.start_at(start as u64);
                    client.phase = ClientPhase::Running;
                    joined_as = Some(client_id);
                }
            }
            Ok(ServerMessage::State {
                tick,
                input_tick,
                inputs_received,
                full,
                roster,
                chunk,
                chunks,
                bodies,
                states,
                removed,
                deferred,
            }) => {
                client.unacknowledged.acknowledge(inputs_received);
                client.add_state_chunk(
                    tick,
                    input_tick,
                    full,
                    roster,
                    chunk,
                    chunks,
                    StateChunk {
                        bodies,
                        states,
                        removed,
                        deferred,
                    },
                );
            }
            Ok(ServerMessage::Timing { slack, oldest_tick }) => {
                if client.phase == ClientPhase::Running {
                    client.stats.input_wait_ticks = Some(slack);
                    client.latest_report = Some(TimingReport { slack, oldest_tick });
                }
            }
            Err(_) => client.undecodable_packets += 1,
        }
    }
    // The round trip is measured from the first Hello, so Hellos wait for the connection: a browser
    // needs seconds to open a WebTransport session, and counting them as round trip made the client
    // start hundreds of ticks ahead of the server, far outside the window the server accepts.
    if client.phase == ClientPhase::Connecting && client.connected && identity.ready() {
        let due = match client.hello_first_sent_at {
            None => true,
            Some(first) => (client.steps - first).is_multiple_of(HELLO_RESEND_TICKS),
        };
        if due {
            let step = client.steps;
            client.hello_first_sent_at.get_or_insert(step);
            let hello = ClientMessage::Hello {
                nonce: client.nonce,
                token: identity.token.clone().or_else(|| client.token.clone()),
            };
            let hello_bytes = wire::encode_client_message(&hello);
            client.stats.bytes_sent += hello_bytes.len() as u64;
            transport.0.send(hello_bytes);
        }
    }
    client.steps += 1;
    client.repeat_full_request();
    let received = std::mem::take(&mut client.received);
    let mut history = world.resource_mut::<PoseHistory>();
    for (tick, state, stale) in received {
        let poses = net_poses_in(&state.states);
        history.record_held(tick, &state.bodies, &poses, CLIENT_HISTORY_TICKS, &stale);
    }
    if let Some(client_id) = joined_as {
        world.insert_resource(NetLocalClient(Some(client_id)));
    }
    world.insert_non_send(transport);
}

fn client_before_tick(world: &mut World) {
    if !world.resource::<NetClient>().replaying {
        pump_transport(world);
    }
    let lines = {
        let mut client = world.resource_mut::<NetClient>();
        if client.phase != ClientPhase::Running {
            // Input made before joining is dropped (see `queue_input`), including what modules
            // queued: it would otherwise pile up and go out as one oversized `Input` on joining.
            world.resource_mut::<NetInputQueue>().lines.clear();
            return;
        }
        if client.replaying {
            client.replay_lines.clone()
        } else {
            std::mem::take(&mut client.pending_inputs)
        }
    };
    // Lines that client modules queued through the contract join the player's input.
    let mut lines = lines;
    if !world.resource::<NetClient>().replaying {
        lines.extend(std::mem::take(
            &mut world.resource_mut::<NetInputQueue>().lines,
        ));
    }
    let own_id = world.resource::<NetClient>().id;
    let input_tick = world.resource::<NetClient>().tick + 1;
    world
        .get_resource_or_insert_with(NetInputTick::default)
        .begin(Some(input_tick));
    for line in &lines {
        // The client predicts its own commands as if it were the sender.
        world.insert_resource(NetCommandSender(Some(own_id)));
        let result = run_command_line(world, line);
        world.insert_resource(NetCommandSender(None));
        if let Err(error) = result {
            world
                .resource_mut::<NetClient>()
                .rejected_lines
                .push(format!("`{line}`: {error}"));
        }
    }
    world.resource_mut::<NetInputTick>().begin(None);
    world.resource_mut::<NetClient>().current_inputs = lines;
}

fn client_after_tick(world: &mut World) {
    if world.resource::<NetClient>().phase != ClientPhase::Running {
        return;
    }
    // A predicting client holds exactly what the wire carries, as the server does
    // (`snap_replicated_bodies_to_wire_steps`), so a correction restores the server's very values.
    if !world.resource::<NetClient>().takes_server_values {
        snap_replicated_bodies_to_wire_steps(world);
    }
    // The view time follows the clock: replayed and catch-up ticks pass no new time on screen
    // (a view moved by them made the other players leap).
    let client = world.resource::<NetClient>();
    if !client.replaying && !client.catching_up {
        // While the clock is slowed, more server time passes per tick (see `tick_pacing.rs`).
        let step = 1.0 / f64::from(client.pacing.time_scale);
        advance_view(world, step);
    }
    let tick = {
        let mut client = world.resource_mut::<NetClient>();
        client.tick += 1;
        client.tick
    };
    let snapshot = (!world.resource::<NetClient>().takes_server_values)
        .then(|| capture_physics(world).expect("a client has physics"));
    let state = read_replicated_state(world);
    let mut client = world.resource_mut::<NetClient>();
    let inputs = std::mem::take(&mut client.current_inputs);
    let replaying = client.replaying;
    client.history.insert(
        tick,
        HistoryEntry {
            snapshot,
            state,
            inputs: inputs.clone(),
        },
    );
    while client.history.len() as u64 > MAX_HISTORY_TICKS {
        client.history.pop_first();
    }
    if !replaying {
        // Kept and repeated until the server acknowledges it (`input_resend.rs`).
        if let Err(problem) = client.unacknowledged.push(tick, inputs) {
            error!("net client: {problem}");
        }
        let mut message = client.unacknowledged.message(tick);
        if let ClientMessage::Input { full_wanted, .. } = &mut message {
            *full_wanted = client.full_wanted;
        }
        let message = wire::encode_client_message(&message);
        if let Some(mut transport) = world.remove_non_send::<ClientTransportBox>() {
            world.resource_mut::<NetClient>().stats.bytes_sent += message.len() as u64;
            transport.0.send(message);
            world.insert_non_send(transport);
        }
    }
}

/// What this machine has of the replicated state now.
fn read_replicated_state(world: &mut World) -> ReplicatedState {
    ReplicatedState {
        bodies: read_replicated_body_states(world),
        states: read_module_states(world),
    }
}

/// Handles the server states received so far: matches them against the history and corrects on a
/// mismatch. Must run outside `FixedMain` (the plugin schedules it before the fixed loop; the
/// in-process harness calls it before each tick).
pub fn process_client_states(world: &mut World) {
    let (mut ready, waiting): (Vec<_>, Vec<_>) = {
        let mut client = world.resource_mut::<NetClient>();
        let present = client.tick;
        std::mem::take(&mut client.pending_states)
            .into_iter()
            .partition(|(tick, ..)| *tick <= present)
    };
    // A client far behind the server (a starved process) would pile up whole states it cannot use
    // yet; it jumps ahead soon (`tick_pacing.rs`), so only the newest few are kept (found by the
    // 32-bot load run: bot processes grew by gigabytes a minute).
    let mut waiting = waiting;
    if waiting.len() > MAX_WAITING_STATES {
        waiting.sort_by_key(|(tick, ..)| *tick);
        let dropped = waiting.len() - MAX_WAITING_STATES;
        waiting.drain(..dropped);
        world.resource_mut::<NetClient>().states_discarded += dropped as u64;
    }
    world.resource_mut::<NetClient>().pending_states = waiting;
    // Only the newest ready state is checked: each is a whole state, so it supersedes the older
    // ones. Checking every one corrected against each in turn, replaying the whole gap once per
    // state: a client at about one frame a second gets about 30 a frame, and a browser in the
    // Dungeon-Crawler full loop spent 8 s replaying 7569 ticks for 87 states in one frame, every
    // frame slower than the last (`a_client_at_one_frame_a_second_corrects_once_a_frame...`).
    ready.sort_by_key(|(tick, ..)| *tick);
    let newest = ready.pop();
    world.resource_mut::<NetClient>().stats.states_superseded += ready.len() as u64;
    if let Some((tick, input_tick, state, stale)) = newest {
        receive_state(world, tick, input_tick, state, &stale);
    }
    keep_pace(world);
}

/// Does what the server's timing reports asked for: runs the missing ticks (live ones: they send
/// inputs), jumps a hopeless gap, or slows the clock.
fn keep_pace(world: &mut World) {
    let mut client = world.resource_mut::<NetClient>();
    if let Some(report) = client.latest_report.take() {
        client.pacing.on_report(report);
    }
    let pacing = world.resource::<NetClient>().pacing;
    if let Some(mut clock) = world.get_resource_mut::<Time<Virtual>>()
        && clock.relative_speed() != pacing.time_scale
    {
        clock.set_relative_speed(pacing.time_scale);
    }
    if pacing.jump == 0 && pacing.catch_up == 0 {
        return;
    }
    if pacing.jump > 0 {
        let mut client = world.resource_mut::<NetClient>();
        let tick = client.tick + pacing.jump;
        client.jump_to(tick);
        client.stats.resyncs += 1;
    }
    for _ in 0..pacing.catch_up {
        world.resource_mut::<NetClient>().catching_up = true;
        simulate_tick(world);
        let mut client = world.resource_mut::<NetClient>();
        client.catching_up = false;
        client.stats.catch_up_ticks += 1;
    }
    let mut client = world.resource_mut::<NetClient>();
    let tick = client.tick;
    client.pacing.adjusted(tick);
}

fn receive_state(
    world: &mut World,
    server_tick: u64,
    input_tick: u64,
    mut server: ReplicatedState,
    stale: &BTreeSet<String>,
) {
    let registry = world.resource::<NetStateRegistry>().clone();
    // Values this build cannot read are left out, or they would force a correction every time.
    let received = server.states.len();
    server.states.retain(|state| state.is_usable(&registry));
    let unusable = (received - server.states.len()) as u64;
    if unusable > 0 {
        warn_once!(
            "net client: the server sends module state this build cannot use (type not registered \
             with `register_net_state`, another `NetState::VERSION` or damaged data); update the \
             older side"
        );
    }
    let awaited = awaited_spawns(world, input_tick, &server.states);
    let takes_server_values = world.resource::<NetClient>().takes_server_values;
    let mut client = world.resource_mut::<NetClient>();
    client.stats.states_received += 1;
    client.stats.unusable_module_states += unusable;
    let Some(entry) = client.history.get(&server_tick) else {
        client.stats.states_without_history += 1;
        return;
    };
    // Entities the server held back (send budget) have older values in this state than its tick:
    // they are taken from the client's own history, so they neither differ nor get applied.
    if !stale.is_empty() {
        substitute_stale(&mut server, &entry.state, stale);
    }
    // Server-driven entities (`NetServerDriven`) are never a difference: their values are taken
    // as they come (`apply_server_driven`), whether the client still has them or not.
    let mut driven = server_driven_names(&server.states);
    driven.extend(server_driven_names(&entry.state.states));
    if takes_server_values {
        driven.extend(server.names());
        driven.extend(entry.state.names());
    }
    // What the server has not been able to make yet is not a difference.
    let predicted: Vec<ModuleState> = entry
        .state
        .states
        .iter()
        .filter(|state| !awaited.contains(&state.entity) && !driven.contains(&state.entity))
        .cloned()
        .collect();
    let server_states: Vec<ModuleState> = server
        .states
        .iter()
        .filter(|state| !driven.contains(&state.entity))
        .cloned()
        .collect();
    let undriven = |bodies: &[BodyState]| -> Vec<BodyState> {
        bodies
            .iter()
            .filter(|body| !driven.contains(&body.name))
            .cloned()
            .collect()
    };
    if state_lists_match(&undriven(&entry.state.bodies), &undriven(&server.bodies))
        && module_state_lists_match(&registry, &predicted, &server_states)
    {
        client.stats.states_matching += 1;
        // Ticks before the confirmed one can never need a rollback again.
        client.history = client.history.split_off(&server_tick);
        apply_server_driven(world, &server, &driven, stale);
        return;
    }
    correct(world, server_tick, &server, &awaited);
    apply_server_driven(world, &server, &driven, stale);
}

/// Replaces the values of the held-back entities `stale` in `server` with the client's own at that
/// tick (`own`), where it has the entity; one it lacks keeps the server's older values.
fn substitute_stale(server: &mut ReplicatedState, own: &ReplicatedState, stale: &BTreeSet<String>) {
    let own_has = own.names_ref();
    let replaced = |name: &str| stale.contains(name) && own_has.contains(name);
    server.bodies.retain(|body| !replaced(&body.name));
    server.states.retain(|value| !replaced(&value.entity));
    server.bodies.extend(
        own.bodies
            .iter()
            .filter(|body| stale.contains(&body.name))
            .cloned(),
    );
    server.states.extend(
        own.states
            .iter()
            .filter(|value| stale.contains(&value.entity))
            .cloned(),
    );
    server.bodies.sort_by(|a, b| a.name.cmp(&b.name));
    server
        .states
        .sort_by(|a, b| (&a.entity, &a.id).cmp(&(&b.entity, &b.id)));
}

/// Puts the server's newest values of the server-driven entities `driven` into the present: their
/// bodies (created or removed as needed) and module states. Nothing else changes, so no rewind.
/// Held-back entities (`stale`) are left as they are: their values are not the newest.
fn apply_server_driven(
    world: &mut World,
    server: &ReplicatedState,
    driven: &BTreeSet<String>,
    stale: &BTreeSet<String>,
) {
    let fresh;
    let driven = if stale.is_empty() {
        driven
    } else {
        fresh = driven
            .difference(stale)
            .cloned()
            .collect::<BTreeSet<String>>();
        &fresh
    };
    if driven.is_empty() {
        return;
    }
    // A client that takes the server's values never rolls back, so an entity retired for a
    // rollback is only in the way when the server lists its name again (it came back into view):
    // without this the client had two entities of one name.
    if world.resource::<NetClient>().takes_server_values {
        let names = server.names_ref();
        let retired: Vec<Entity> = world
            .query_filtered::<(Entity, &Name), (With<RetiredEntity>, Without<crate::PhysicsProxyOf>)>()
            .iter(world)
            .filter(|(_, name)| names.contains(name.as_str()))
            .map(|(entity, _)| entity)
            .collect();
        for entity in retired {
            world.despawn(entity);
        }
    }
    let bodies: Vec<BodyState> = server
        .bodies
        .iter()
        .filter(|body| driven.contains(&body.name))
        .cloned()
        .collect();
    let report = apply_body_states(world, &bodies);
    for name in &report.unknown_to_world {
        if let Some(state) = bodies.iter().find(|state| &state.name == name) {
            create_or_place_body(world, state);
        }
    }
    let server_names: BTreeSet<&str> = server.names_ref();
    for name in &report.missing_from_states {
        if driven.contains(name) && !server_names.contains(name.as_str()) {
            despawn_body_named(world, name);
        }
    }
    apply_driven_module_states(world, &server.states, driven);
    sync_net_poses(world);
    sync_body_readouts(world);
}

/// Marks the predicted spawns the server lists as confirmed, and returns the names of those it
/// cannot list yet: it has not run inputs far enough past the one that made them.
fn awaited_spawns(world: &mut World, input_tick: u64, server: &[ModuleState]) -> BTreeSet<String> {
    let listed: BTreeSet<&str> = server.iter().map(|state| state.entity.as_str()).collect();
    let mut awaited = BTreeSet::new();
    let mut spawns = world.query::<(&Name, &mut PredictedSpawn)>();
    for (name, mut spawn) in spawns.iter_mut(world) {
        if listed.contains(name.as_str()) {
            spawn.confirmed = true;
        } else if !spawn.confirmed && input_tick < spawn.input_tick + PREDICTION_REORDER_TICKS {
            awaited.insert(name.as_str().to_string());
        }
    }
    awaited
}

/// Rewinds to `server_tick`, applies the server's states and replays the inputs since.
fn correct(
    world: &mut World,
    server_tick: u64,
    server: &ReplicatedState,
    awaited: &BTreeSet<String>,
) {
    let server_bodies = &server.bodies;
    let replay_inputs: Vec<(u64, Vec<String>)> = {
        let client = world.resource::<NetClient>();
        let present = client.tick;
        // Nothing to replay when the server's tick is the client's present (a range whose start is
        // past its end would panic).
        if server_tick < present {
            client
                .history
                .range(server_tick + 1..=present)
                .map(|(tick, entry)| (*tick, entry.inputs.clone()))
                .collect()
        } else {
            Vec::new()
        }
    };
    // Where everything is now, before the restore moves the transforms back: the correction's jump
    // is the difference between this and the present after the replay.
    let drawn_before = poses_before_correction(world);
    // Restore from the history entry (taken out and put back, so the world can be borrowed mutably).
    let entry = world
        .resource_mut::<NetClient>()
        .history
        .remove(&server_tick)
        .expect("checked above");
    // A client without snapshots (it takes the server's values) never gets here; refuse anyway.
    let restored = entry
        .snapshot
        .as_ref()
        .is_some_and(|snapshot| restore_physics(world, snapshot).is_ok());
    world
        .resource_mut::<NetClient>()
        .history
        .insert(server_tick, entry);
    if !restored {
        world.resource_mut::<NetClient>().stats.refused_rollbacks += 1;
        return;
    }
    world.resource_mut::<NetClient>().stats.corrections += 1;
    // An entity the server still lists is alive, even if this client had removed it.
    let listed = server.states.iter().map(|state| state.entity.as_str());
    revive_retired_entities(world, &listed.collect());
    // Bodies the server has and this client lacks are created at the server's pose; bodies the
    // server lacks are removed.
    let report = apply_body_states(world, server_bodies);
    for name in &report.unknown_to_world {
        if let Some(state) = server_bodies.iter().find(|state| &state.name == name) {
            create_body_from_state(world, state);
        }
    }
    for name in &report.missing_from_states {
        despawn_body_named(world, name);
    }
    // After the bodies, so a body created above gets its module state.
    apply_module_states(world, &server.states, awaited);
    sync_net_poses(world);
    // The replay's first tick must read the corrected poses and velocities.
    sync_body_readouts(world);
    // Replay: the history of every tick after `server_tick` is rebuilt.
    {
        let mut client = world.resource_mut::<NetClient>();
        client.history.retain(|tick, _| *tick <= server_tick);
        client.tick = server_tick;
        client.replaying = true;
    }
    world.insert_resource(NetReplaying(true));
    // Module systems keep queueing lines in `NetInputQueue` while ticks replay, but a replay runs
    // the recorded inputs instead. Set aside the lines queued for the next real tick and put them
    // back afterwards; without this the replay's lines pile up and go out as one oversized `Input`
    // that the server refuses (found by `net.stats` on the players scenario).
    let queued_for_next_tick = std::mem::take(&mut world.resource_mut::<NetInputQueue>().lines);
    for (_, lines) in replay_inputs {
        world.resource_mut::<NetClient>().replay_lines = lines;
        simulate_tick(world);
        world.resource_mut::<NetClient>().stats.replayed_ticks += 1;
        world.resource_mut::<NetInputQueue>().lines.clear();
    }
    world.resource_mut::<NetInputQueue>().lines = queued_for_next_tick;
    world.insert_resource(NetReplaying(false));
    absorb_correction(world, &drawn_before);
    let mut client = world.resource_mut::<NetClient>();
    client.replaying = false;
    client.replay_lines.clear();
    // The corrected state at `server_tick` is the server's.
    if let Some(entry) = client.history.get_mut(&server_tick) {
        entry.state = server.clone();
    }
}

/// Creates a body the client did not know, at the server's pose (any shape): the description and the
/// list of replicated kinds come from the state, so it behaves like the server's body.
fn create_body_from_state(world: &mut World, state: &BodyState) {
    replace_stand_in(world, &state.name);
    spawn_body_from_description(
        world,
        &state.name,
        &state.description,
        Replicated::of(&state.synced),
        Transform {
            translation: state.translation,
            rotation: state.rotation,
            scale: Vec3::ONE,
        },
    );
}

/// Creates a body the server lists, or, when one of that name was created but has no physics body
/// yet (its proxy comes with the next tick), moves that one: several states can be applied in one
/// frame, and each found the new body "unknown" and made another of the same name (seen with
/// `takes_server_values`, the 32-bot load run).
fn create_or_place_body(world: &mut World, state: &BodyState) {
    let waiting = world
        .query_filtered::<(Entity, &Name), (With<PhysicsBody>, Without<RetiredEntity>)>()
        .iter(world)
        .find(|(_, name)| name.as_str() == state.name)
        .map(|(entity, _)| entity);
    match waiting {
        Some(entity) => {
            world.entity_mut(entity).insert(Transform {
                translation: state.translation,
                rotation: state.rotation,
                scale: Vec3::ONE,
            });
        }
        None => create_body_from_state(world, state),
    }
}

/// Despawns the body with this name that the server no longer has (not a retired one: it is not
/// part of the shared state).
fn despawn_body_named(world: &mut World, name: &str) {
    let mut query =
        world.query_filtered::<(Entity, &Name), (With<PhysicsBody>, Without<RetiredEntity>)>();
    let found: Vec<Entity> = query
        .iter(world)
        .filter(|(_, entity_name)| entity_name.as_str() == name)
        .map(|(entity, _)| entity)
        .collect();
    for entity in found {
        world.despawn(entity);
    }
}
