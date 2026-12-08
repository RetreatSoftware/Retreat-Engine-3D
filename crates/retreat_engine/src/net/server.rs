//! The server side, as a resource plus systems inside the simulation's own `World`.
//!
//! [`install_server`] adds a [`NetServer`] resource, a transport (a non-`Send` resource: transports are
//! driven from the game thread) and two systems around every fixed tick:
//! - `server_before_tick` (`FixedFirst`): reads the transport, answers `Hello` with `Welcome` (after the
//!   identity check), buffers inputs and runs the command lines that are due for this tick (only commands
//!   on the allow-list);
//! - `server_after_tick` (`FixedLast`): counts the tick and, every `state_interval_ticks`, broadcasts the
//!   state of the physics bodies to every known client (full or delta, see `state_delta.rs`).
//!
//! **What each client gets** (`Audiences::view`): private entities only to their owner
//! (`NetPrivateTo`) and zoned entities only to clients whose viewer is in the same zone and near
//! enough (`NetInterestZone`, `NetViewer`, `NetInterestRadius`; rule `is_interesting`, crawler plan
//! CE3). So every client has its own `DeltaEncoder`: what one client stopped seeing is a removal for
//! that client only, and an entity coming into view is new to it.
//!
//! **Hardening** (limits in `limits.rs`, counters in [`ServerStats`]): every datagram passes its
//! connection's `ConnectionGuard` (size, rate, mute for repeat offenders) before it is decoded; inputs
//! are checked for line count, line length and a sane tick; connections are capped and a connection that
//! never joins is dropped; who may join is decided by the contract's `NetIdentity`. Nothing a client
//! sends can panic the server: every refusal is counted.
//!
//! **One connection per player id** (decided 2026-11-27, crawler plan CE1): when a hello is allowed
//! as a player id that another open connection already holds (a reload, a second browser with the
//! same login), the older connection is disconnected (`NetClientLeft` for it, counted in
//! `ServerStats::connections_replaced`, not a refusal) and the new one joins. Whenever a player id
//! joins that had another client id earlier in this server's life, the server also writes
//! `NetClientRejoined`, so a module can move that player's entity to the new client id.
//!
//! Because these run inside `FixedMain`, a real app (Bevy's fixed loop) and the in-process harness
//! (`simulate_tick`) run exactly the same server code.

use std::collections::{BTreeMap, BTreeSet};

use bevy::app::{FixedFirst, FixedLast};
use bevy::prelude::*;
use retreat_engine_api::{
    MAX_REWIND_TICKS, NetAllowedCommands, NetClientJoined, NetClientLeft, NetClientRejoined,
    NetCommandSender, NetIdentity, NetIdentityDecision, NetIdentityRequest, NetInputTick,
    NetInterestRadius, NetInterestZone, NetPlayerIds, NetPrivateTo, NetStateRegistry, NetViewer,
    NetZoneWide, RetiredEntity, is_interesting, run_command_line,
};

use super::body_state::{
    BodyState, read_replicated_body_states, snap_replicated_bodies_to_wire_steps,
};
use super::input_resend::ReceivedInputs;
use super::lag_compensation::{PoseHistory, read_net_poses};
use super::limits::{
    ConnectionGuard, Refusal, ServerLimits, Verdict, check_entry_ticks, check_input_content,
    check_input_shape,
};
use super::module_state::{MAX_MODULE_STATE_BYTES, ModuleState, encoded_size, read_module_states};
use super::state_delta::{
    DeltaEncoder, PreparedState, ReplicatedState, SendContext, StateView, split_into_chunks,
};
use super::tick_pacing::{InputWindow, TIMING_INTERVAL_TICKS, schedule_input};
use super::tick_time::TickTimes;
use super::transport::{ConnectionId, ServerEvent, ServerTransport};
use super::wire;
use super::{ClientMessage, InputEntry, ServerMessage};
use crate::command_script::fail_running_script;

/// How the server behaves.
#[derive(Clone, Debug)]
pub struct ServerConfig {
    /// Command ids clients may run (anything else is refused).
    pub allowed_commands: Vec<String>,
    /// Ticks between state broadcasts (1 = every tick).
    pub state_interval_ticks: u64,
    /// Rate limits, validation caps, connection cap and join timeout.
    pub limits: ServerLimits,
    /// Bytes each broadcast may send one client beyond what must arrive (scaling plan S3,
    /// `state_delta.rs`; `DEFAULT_SEND_BUDGET_BYTES` unless a game measured another).
    pub send_budget_bytes: usize,
}

/// What the state broadcasts sent (scaling plan S3; `net.stats` prints it as `net-send`).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SendStats {
    /// Broadcasts encoded (one per client per state tick).
    pub broadcasts: u64,
    /// Of them full states (joins and requests after a client fell out of step).
    pub full_states: u64,
    /// Broadcasts whose must-arrive part alone was over the budget.
    pub over_budget: u64,
    /// Changed entities held back for a later broadcast (summed over broadcasts).
    pub held_back: u64,
    /// Bytes of the listed bodies, values and lists (without message headers).
    pub payload_bytes: u64,
}

/// How often the server refused something. Every counter only grows.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ServerStats {
    /// Datagrams dropped unread because their connection was muted.
    pub datagrams_muted: u64,
    /// Datagrams larger than `max_datagram_bytes`.
    pub datagrams_too_large: u64,
    /// Datagrams over the per-window limit.
    pub datagrams_rate_limited: u64,
    /// Inputs over the per-window limit.
    pub inputs_rate_limited: u64,
    /// Inputs with too many lines or a line too long.
    pub inputs_bad_shape: u64,
    /// Inputs whose tick was too far ahead of the server's (a violation).
    pub inputs_bad_tick: u64,
    /// Inputs whose tick was too far behind the server's (dropped; not a violation).
    pub inputs_too_old: u64,
    /// Inputs that arrived only repeated in a later tick's message: their own datagram was lost
    /// or late (`input_resend.rs`). Without the repeat their lines would never have run.
    pub inputs_recovered: u64,
    /// Hellos whose token was too long.
    pub tokens_too_long: u64,
    /// Times a connection was muted (see `limits.rs`).
    pub connections_muted: u64,
    /// Connections disconnected for repeated violations.
    pub connections_kicked: u64,
    /// Connections refused because `max_connections` were open.
    pub connections_refused_full: u64,
    /// Connections disconnected because they never joined in time.
    pub join_timeouts: u64,
    /// Hellos the identity check denied.
    pub identity_denied: u64,
    /// Older connections closed because the same player id joined again (not a refusal).
    pub connections_replaced: u64,
    /// Bytes of every datagram received (including refused ones).
    pub bytes_received: u64,
    /// Bytes of every datagram sent (one count per receiving connection).
    pub bytes_sent: u64,
}

impl ServerStats {
    /// Every refusal counter that is not zero, as `name=count, ...`, so a failed check names the
    /// cause (`none` when all are zero).
    pub fn refusal_breakdown(&self) -> String {
        let counters = [
            ("datagrams_muted", self.datagrams_muted),
            ("datagrams_too_large", self.datagrams_too_large),
            ("datagrams_rate_limited", self.datagrams_rate_limited),
            ("inputs_rate_limited", self.inputs_rate_limited),
            ("inputs_bad_shape", self.inputs_bad_shape),
            ("inputs_bad_tick", self.inputs_bad_tick),
            ("tokens_too_long", self.tokens_too_long),
            ("connections_muted", self.connections_muted),
            ("connections_kicked", self.connections_kicked),
            ("connections_refused_full", self.connections_refused_full),
            ("join_timeouts", self.join_timeouts),
            ("identity_denied", self.identity_denied),
        ];
        let named: Vec<String> = counters
            .iter()
            .filter(|(_, count)| *count > 0)
            .map(|(name, count)| format!("{name}={count}"))
            .collect();
        if named.is_empty() {
            "none".to_string()
        } else {
            named.join(", ")
        }
    }

    /// Every refusal counter added up: what `assert.net_refusals_at_most` checks. Byte counters
    /// are not refusals.
    pub fn refusals(&self) -> u64 {
        self.datagrams_muted
            + self.datagrams_too_large
            + self.datagrams_rate_limited
            + self.inputs_rate_limited
            + self.inputs_bad_shape
            + self.inputs_bad_tick
            + self.tokens_too_long
            + self.connections_muted
            + self.connections_kicked
            + self.connections_refused_full
            + self.join_timeouts
            + self.identity_denied
    }
}

/// What the server tracks per open connection.
struct ConnectionState {
    guard: ConnectionGuard,
    connected_at: u64,
    /// Mutes of `guard` already added to `ServerStats::connections_muted`.
    mutes_counted: u32,
    /// How early its inputs arrived since the last timing report.
    timing: InputWindow,
    /// The tick of the last late input scheduled for it (see `schedule_input`).
    spread_end: u64,
    /// The highest input tick run so far (sent back with every state).
    ran_input: u64,
    /// The inputs received so far (acknowledged with every state; `input_resend.rs`).
    received: ReceivedInputs,
    /// The newest full-state request (`ClientMessage::Input::full_wanted`) already answered.
    full_served: u64,
}

/// One input waiting to run: (client id, the client's tick of it, command lines).
type BufferedInput = (u32, u64, Vec<String>);

/// The authoritative simulation's networking state.
#[derive(Resource)]
pub struct NetServer {
    /// The last tick simulated (0 before the first).
    pub tick: u64,
    /// Inputs waiting for their tick: tick -> (client id, input tick, lines), in arrival order.
    buffered: BTreeMap<u64, Vec<BufferedInput>>,
    state_interval: u64,
    /// Connections that said hello and were let in.
    known: BTreeSet<ConnectionId>,
    /// Inputs that arrived after their tick and ran late.
    pub late_inputs: u64,
    /// Lines refused (command not allowed, or the command failed).
    pub rejected_lines: Vec<String>,
    /// The state broadcast most recently.
    pub last_broadcast: Option<(u64, Vec<BodyState>)>,
    /// The module states of the broadcast made most recently.
    pub last_broadcast_states: Vec<ModuleState>,
    /// Module state values too large for a datagram, never sent (each also fails a running script).
    pub oversized_states: u64,
    /// Packets that could not be decoded.
    pub undecodable_packets: u64,
    /// Refusal counters.
    pub stats: ServerStats,
    /// How long each tick takes to simulate (`tick_time.rs`).
    pub tick_times: TickTimes,
    /// What the state broadcasts sent.
    pub send_stats: SendStats,
    send_budget_bytes: usize,
    limits: ServerLimits,
    /// Every open connection, joined or not.
    connections: BTreeMap<ConnectionId, ConnectionState>,
    /// Per joined client: decides which bodies and values each broadcast lists (see
    /// `state_delta.rs`), from what that client may see.
    deltas: BTreeMap<ConnectionId, DeltaEncoder>,
    /// Per joined client: the entity names its last state listed or kept (interest hysteresis).
    seen: BTreeMap<ConnectionId, BTreeSet<String>>,
    /// Each player id's latest client id in this server's life (see the module docs).
    player_clients: BTreeMap<String, u32>,
}

impl NetServer {
    /// How many clients have said hello (and are still connected).
    pub fn client_count(&self) -> usize {
        self.known.len()
    }

    /// How many connections are open, joined or not.
    pub fn connection_count(&self) -> usize {
        self.connections.len()
    }
}

/// The server's transport (not `Send`: kept as a non-send resource).
struct ServerTransportBox(Box<dyn ServerTransport>);

/// Adds the server to `app`: the resource, the transport and the two tick systems.
pub fn install_server(
    app: &mut App,
    config: ServerConfig,
    transport: impl ServerTransport + 'static,
) {
    // The allow-list is a contract resource that modules add to; the config's ids are added to it.
    app.init_resource::<NetAllowedCommands>();
    app.world_mut()
        .resource_mut::<NetAllowedCommands>()
        .0
        .extend(config.allowed_commands);
    app.init_resource::<NetIdentity>();
    app.init_resource::<NetPlayerIds>();
    app.init_resource::<NetStateRegistry>();
    app.init_resource::<PoseHistory>();
    app.insert_resource(NetServer {
        tick: 0,
        buffered: BTreeMap::new(),
        state_interval: config.state_interval_ticks.max(1),
        known: BTreeSet::new(),
        late_inputs: 0,
        rejected_lines: Vec::new(),
        last_broadcast: None,
        last_broadcast_states: Vec::new(),
        oversized_states: 0,
        undecodable_packets: 0,
        stats: ServerStats::default(),
        tick_times: TickTimes::default(),
        send_stats: SendStats::default(),
        send_budget_bytes: config.send_budget_bytes,
        limits: config.limits,
        connections: BTreeMap::new(),
        deltas: BTreeMap::new(),
        seen: BTreeMap::new(),
        player_clients: BTreeMap::new(),
    })
    .insert_non_send(ServerTransportBox(Box::new(transport)))
    .add_systems(FixedFirst, server_before_tick)
    .add_systems(FixedLast, server_after_tick);
}

fn server_before_tick(world: &mut World) {
    let Some(mut transport) = world.remove_non_send::<ServerTransportBox>() else {
        return;
    };
    world.resource_mut::<NetServer>().tick_times.start();
    world.resource_scope(|world, mut server: Mut<NetServer>| {
        let next = server.tick + 1;
        for event in transport.0.poll() {
            match event {
                ServerEvent::Connected(id) => {
                    if server.connections.len() >= server.limits.max_connections {
                        server.stats.connections_refused_full += 1;
                        warn!(
                            "net server: connection {id} refused: {} connections are open (`max_connections`)",
                            server.connections.len()
                        );
                        transport.0.disconnect(id);
                    } else {
                        server.connections.insert(
                            id,
                            ConnectionState {
                                guard: ConnectionGuard::new(next),
                                connected_at: next,
                                mutes_counted: 0,
                                timing: InputWindow::default(),
                                spread_end: 0,
                                ran_input: 0,
                                received: ReceivedInputs::default(),
                                full_served: 0,
                            },
                        );
                    }
                }
                ServerEvent::Disconnected(id) => forget_connection(world, &mut server, id),
                ServerEvent::Packet { from, bytes } => {
                    server.stats.bytes_received += bytes.len() as u64;
                    handle_packet(world, &mut server, &mut *transport.0, next, from, &bytes);
                }
            }
        }
        drop_connections_that_never_joined(world, &mut server, &mut *transport.0, next);
        let mut due = server.buffered.remove(&next).unwrap_or_default();
        due.sort_by_key(|(client_id, ..)| *client_id);
        for (client_id, input_tick, lines) in due {
            // A client that was disconnected after sending runs nothing.
            if !server.known.contains(&client_id) {
                continue;
            }
            if let Some(state) = server.connections.get_mut(&client_id) {
                state.ran_input = state.ran_input.max(input_tick);
            }
            world
                .get_resource_or_insert_with(NetInputTick::default)
                .begin(Some(input_tick));
            for line in lines {
                run_allowed_line(world, &mut server, client_id, &line);
            }
            world.resource_mut::<NetInputTick>().begin(None);
        }
    });
    world.insert_non_send(transport);
    world.resource_mut::<NetServer>().tick_times.next_part();
}

/// Forgets a connection: tells modules the client left when it had joined.
fn forget_connection(world: &mut World, server: &mut NetServer, id: ConnectionId) {
    server.connections.remove(&id);
    server.deltas.remove(&id);
    server.seen.remove(&id);
    if server.known.remove(&id) {
        world.write_message(NetClientLeft { client_id: id });
        world.resource_mut::<NetPlayerIds>().0.remove(&id);
    }
}

/// Ends a connection from the server's side and forgets it.
fn drop_connection(
    world: &mut World,
    server: &mut NetServer,
    transport: &mut dyn ServerTransport,
    id: ConnectionId,
) {
    transport.disconnect(id);
    forget_connection(world, server, id);
}

/// Counts a refusal in the server's stats.
fn count_refusal(stats: &mut ServerStats, refusal: Refusal) {
    match refusal {
        Refusal::Muted => stats.datagrams_muted += 1,
        Refusal::DatagramTooLarge => stats.datagrams_too_large += 1,
        Refusal::DatagramRate => stats.datagrams_rate_limited += 1,
        Refusal::InputRate => stats.inputs_rate_limited += 1,
        // Counted in `NetServer::undecodable_packets`.
        Refusal::Undecodable => {}
        Refusal::InputShape => stats.inputs_bad_shape += 1,
        Refusal::InputTick => stats.inputs_bad_tick += 1,
        Refusal::InputTooOld => stats.inputs_too_old += 1,
        Refusal::TokenTooLong => stats.tokens_too_long += 1,
    }
}

/// Applies a guard's verdict: counts the refusal and disconnects an offender. Returns true when the
/// datagram or input may be used.
fn apply_verdict(
    world: &mut World,
    server: &mut NetServer,
    transport: &mut dyn ServerTransport,
    id: ConnectionId,
    verdict: Verdict,
) -> bool {
    if let Some(state) = server.connections.get_mut(&id) {
        let mutes = state.guard.mutes();
        server.stats.connections_muted += u64::from(mutes - state.mutes_counted);
        state.mutes_counted = mutes;
    }
    match verdict {
        Verdict::Accept => true,
        Verdict::Refuse(refusal) => {
            count_refusal(&mut server.stats, refusal);
            false
        }
        Verdict::Disconnect(refusal) => {
            count_refusal(&mut server.stats, refusal);
            server.stats.connections_kicked += 1;
            warn!(
                "net server: connection {id} disconnected after repeated violations (last: {refusal:?}); \
                 limits are `ServerLimits` in net/limits.rs"
            );
            drop_connection(world, server, transport, id);
            false
        }
    }
}

/// Records a content violation of connection `id` (its datagram was accepted but is wrong).
fn refuse_content(
    world: &mut World,
    server: &mut NetServer,
    transport: &mut dyn ServerTransport,
    now: u64,
    id: ConnectionId,
    refusal: Refusal,
) {
    let limits = server.limits;
    let Some(state) = server.connections.get_mut(&id) else {
        return;
    };
    let verdict = state.guard.violation(&limits, now, refusal);
    apply_verdict(world, server, transport, id, verdict);
}

fn handle_packet(
    world: &mut World,
    server: &mut NetServer,
    transport: &mut dyn ServerTransport,
    next: u64,
    from: ConnectionId,
    bytes: &[u8],
) {
    let limits = server.limits;
    // A packet from a connection the server does not track (refused or already dropped) is ignored.
    let Some(state) = server.connections.get_mut(&from) else {
        return;
    };
    let verdict = state.guard.admit_datagram(&limits, next, bytes.len());
    if !apply_verdict(world, server, transport, from, verdict) {
        return;
    }
    match wire::decode_client_message(bytes) {
        Ok(ClientMessage::Hello { nonce, token }) => {
            if token
                .as_ref()
                .is_some_and(|text| text.len() > limits.max_token_bytes)
            {
                refuse_content(world, server, transport, next, from, Refusal::TokenTooLong);
                return;
            }
            if !server.known.contains(&from) {
                let request = NetIdentityRequest {
                    connection_id: from,
                    token: token.as_deref(),
                };
                let decision = world.resource::<NetIdentity>().0.check(request);
                match decision {
                    NetIdentityDecision::Allow { player_id } => {
                        let previous = server.player_clients.get(&player_id).copied();
                        if let Some(older) = previous.filter(|older| server.known.contains(older)) {
                            server.stats.connections_replaced += 1;
                            info!(
                                "net server: player `{player_id}` joined again as client {from};                                  its older connection {older} is closed (one connection per player)"
                            );
                            drop_connection(world, server, transport, older);
                        }
                        server.player_clients.insert(player_id.clone(), from);
                        server.known.insert(from);
                        // A new encoder: its first broadcast is full.
                        server.deltas.insert(from, DeltaEncoder::default());
                        server.seen.insert(from, BTreeSet::new());
                        world
                            .resource_mut::<NetPlayerIds>()
                            .0
                            .insert(from, player_id);
                        world.write_message(NetClientJoined { client_id: from });
                        if let Some(previous_client_id) = previous {
                            world.write_message(NetClientRejoined {
                                client_id: from,
                                previous_client_id,
                            });
                        }
                    }
                    NetIdentityDecision::Deny { reason } => {
                        server.stats.identity_denied += 1;
                        warn!(
                            "net server: connection {from} denied by the identity check: {reason}"
                        );
                        drop_connection(world, server, transport, from);
                        return;
                    }
                }
            }
            let welcome = ServerMessage::Welcome {
                nonce,
                client_id: from,
                tick: server.tick,
            };
            let welcome_bytes = wire::encode_server_message(&welcome);
            server.stats.bytes_sent += welcome_bytes.len() as u64;
            transport.send(from, welcome_bytes);
        }
        Ok(ClientMessage::Input {
            tick,
            newest,
            entries,
            full_wanted,
        }) => {
            // Input from a connection that never said hello is ignored.
            if !server.known.contains(&from) {
                return;
            }
            let Some(state) = server.connections.get_mut(&from) else {
                return;
            };
            let verdict = state.guard.admit_input(&limits, next);
            if !apply_verdict(world, server, transport, from, verdict) {
                return;
            }
            // The message's own tick reports the client's timing (also without lines).
            let refusal = check_input_content(&limits, next, tick, &[])
                .or_else(|| {
                    entries
                        .iter()
                        .find_map(|entry| check_input_shape(&limits, &entry.lines))
                })
                .or_else(|| check_entry_ticks(tick, newest, &entries));
            // Refused for its tick or not, the client needs to hear how far off it is.
            if matches!(
                refusal,
                None | Some(Refusal::InputTooOld) | Some(Refusal::InputTick)
            ) && let Some(state) = server.connections.get_mut(&from)
            {
                state.timing.record(next, tick);
            }
            if let Some(refusal) = refusal {
                if refusal == Refusal::InputTooOld {
                    server.stats.inputs_too_old += 1;
                    return;
                }
                refuse_content(world, server, transport, next, from, refusal);
                return;
            }
            // The input of a tick that is already running or past is late (counted per message:
            // each message is its tick's input, with lines or not).
            if tick < next {
                server.late_inputs += 1;
            }
            let Some(state) = server.connections.get_mut(&from) else {
                return;
            };
            // A client out of step asks for a full state; each request is answered once (it
            // repeats the request until a full state at or after it arrives).
            let wants_full = full_wanted > state.full_served;
            if wants_full {
                state.full_served = full_wanted;
            }
            if wants_full && let Some(encoder) = server.deltas.get_mut(&from) {
                encoder.request_full_state();
            }
            let Some(state) = server.connections.get_mut(&from) else {
                return;
            };
            // Each input once, in number order, however many messages repeat it
            // (`input_resend.rs`).
            let (fresh, recovered) = state.received.take_new(tick, entries);
            let has_all = state.received.has_all(newest);
            server.stats.inputs_recovered += recovered;
            let mut due: Vec<(u64, Vec<String>)> = fresh
                .into_iter()
                .map(|InputEntry { tick, lines, .. }| (tick, lines))
                .collect();
            // A tick without lines still runs (empty), so `ran_input` follows the client's
            // ticks: a predicted spawn the server refused is given up once later ticks ran. Only
            // when the server has every input up to the client's newest: an older input still on
            // its way must not count as run.
            if has_all && !due.iter().any(|(entry_tick, _)| *entry_tick == tick) {
                due.push((tick, Vec::new()));
            }
            for (tick, lines) in due {
                if check_input_content(&limits, next, tick, &lines) == Some(Refusal::InputTooOld) {
                    server.stats.inputs_too_old += 1;
                    continue;
                }
                // An input for a tick that is already running or past runs late: in the next
                // ticks, one per tick, so a burst does not collapse into one tick.
                let Some(state) = server.connections.get_mut(&from) else {
                    return;
                };
                let target = schedule_input(next, tick, &mut state.spread_end);
                server
                    .buffered
                    .entry(target)
                    .or_default()
                    .push((from, tick, lines));
            }
        }
        Err(_) => {
            server.undecodable_packets += 1;
            refuse_content(world, server, transport, next, from, Refusal::Undecodable);
        }
    }
}

fn drop_connections_that_never_joined(
    world: &mut World,
    server: &mut NetServer,
    transport: &mut dyn ServerTransport,
    now: u64,
) {
    let timeout = server.limits.join_timeout_ticks;
    let late: Vec<ConnectionId> = server
        .connections
        .iter()
        .filter(|(id, state)| {
            !server.known.contains(id) && now.saturating_sub(state.connected_at) >= timeout
        })
        .map(|(id, _)| *id)
        .collect();
    for id in late {
        server.stats.join_timeouts += 1;
        warn!(
            "net server: connection {id} dropped: no accepted hello within {timeout} ticks (`join_timeout_ticks`)"
        );
        drop_connection(world, server, transport, id);
    }
}

fn run_allowed_line(world: &mut World, server: &mut NetServer, client_id: u32, line: &str) {
    let command_id = line.split_whitespace().next().unwrap_or("");
    let allowed = world
        .resource::<NetAllowedCommands>()
        .0
        .contains(command_id);
    if !allowed {
        server.rejected_lines.push(format!(
            "`{line}`: command `{command_id}` is not allowed from clients"
        ));
        return;
    }
    world.insert_resource(NetCommandSender(Some(client_id)));
    let result = run_command_line(world, line);
    world.insert_resource(NetCommandSender(None));
    if let Err(error) = result {
        server.rejected_lines.push(format!("`{line}`: {error}"));
    }
}

fn server_after_tick(world: &mut World) {
    let Some(mut transport) = world.remove_non_send::<ServerTransportBox>() else {
        return;
    };
    world.resource_mut::<NetServer>().tick_times.next_part();
    // The simulation holds exactly what the wire carries (see the function's docs).
    snap_replicated_bodies_to_wire_steps(world);
    let (due, tick, known) = {
        let mut server = world.resource_mut::<NetServer>();
        server.tick += 1;
        (
            server.tick.is_multiple_of(server.state_interval),
            server.tick,
            server.known.clone(),
        )
    };
    if tick.is_multiple_of(TIMING_INTERVAL_TICKS) {
        send_timing_reports(world, &mut *transport.0);
    }
    // Every tick, for lag-compensated casts.
    let bodies = read_replicated_body_states(world);
    let poses = read_net_poses(world);
    world
        .resource_mut::<PoseHistory>()
        .record(tick, &bodies, &poses, MAX_REWIND_TICKS);
    if due {
        let state = ReplicatedState {
            bodies,
            states: sendable_module_states(world),
        };
        let prepared = PreparedState::of(&state);
        let interest = InterestPicture::read(world);
        let audiences = Audiences::of(&prepared, &interest);
        let positions = entity_positions(&state, &interest);
        for id in &known {
            let mut server = world.resource_mut::<NetServer>();
            let server = &mut *server;
            let seen = server.seen.remove(id).unwrap_or_default();
            let (view, now_seen) = audiences.view(&prepared, &interest, *id, &seen);
            server.seen.insert(*id, now_seen);
            let context = SendContext {
                budget: server.send_budget_bytes,
                viewer: interest.viewers.get(id).map(|(_, position)| *position),
                must: interest.must_for(*id),
                positions: Some(&positions),
            };
            let encoded = server
                .deltas
                .entry(*id)
                .or_default()
                .encode_view(&view, &context);
            server.send_stats.broadcasts += 1;
            server.send_stats.full_states += u64::from(encoded.full);
            server.send_stats.over_budget += u64::from(encoded.bytes > context.budget);
            server.send_stats.held_back += encoded.deferred.len() as u64;
            server.send_stats.payload_bytes += encoded.bytes as u64;
            let full = encoded.full;
            let roster = encoded.roster;
            // At least one message even when there is nothing to list, so the client hears the tick.
            let pieces = split_into_chunks(encoded);
            let chunks = pieces.len() as u16;
            let input_tick = server
                .connections
                .get(id)
                .map_or(0, |state| state.ran_input);
            let inputs_received = server
                .connections
                .get(id)
                .map_or(0, |state| state.received.through);
            for (index, piece) in pieces.into_iter().enumerate() {
                // Encoded per client: each hears how far its own inputs were run.
                let bytes = wire::encode_server_message(&ServerMessage::State {
                    tick,
                    input_tick,
                    inputs_received,
                    full,
                    roster,
                    chunk: index as u16,
                    chunks,
                    bodies: piece.bodies,
                    states: piece.states,
                    removed: piece.removed,
                    deferred: piece.deferred,
                });
                server.stats.bytes_sent += bytes.len() as u64;
                transport.0.send(*id, bytes);
            }
        }
        let mut server = world.resource_mut::<NetServer>();
        server.last_broadcast_states = state.states;
        server.last_broadcast = Some((tick, state.bodies));
    }
    world.insert_non_send(transport);
    world.resource_mut::<NetServer>().tick_times.finish();
}

/// What decides who sees what, read once per broadcast.
struct InterestPicture {
    /// Entities sent to one client only, and that client.
    private: BTreeMap<String, ConnectionId>,
    /// Zoned entities: zone, position and whether the whole zone sees it (`NetZoneWide`).
    zoned: BTreeMap<String, (String, Vec3, bool)>,
    /// Each client's viewer: zone and position.
    viewers: BTreeMap<ConnectionId, (String, Vec3)>,
    /// Per client: the entities that must arrive whenever they change, whatever the send budget
    /// (its own character and its private entities).
    must: BTreeMap<ConnectionId, BTreeSet<String>>,
    radius: Option<f32>,
}

impl InterestPicture {
    fn read(world: &mut World) -> Self {
        let private = private_entities(world);
        let mut zoned_query =
            world.query_filtered::<(&Name, &NetInterestZone, &Transform, Has<NetZoneWide>), Without<RetiredEntity>>();
        let zoned = zoned_query
            .iter(world)
            .map(|(name, zone, transform, zone_wide)| {
                (
                    name.as_str().to_string(),
                    (zone.0.clone(), transform.translation, zone_wide),
                )
            })
            .collect();
        let mut viewer_query = world
            .query_filtered::<(&NetViewer, &NetInterestZone, &Transform), Without<RetiredEntity>>();
        let viewers = viewer_query
            .iter(world)
            .map(|(viewer, zone, transform)| {
                (viewer.client_id, (zone.0.clone(), transform.translation))
            })
            .collect();
        let mut must: BTreeMap<ConnectionId, BTreeSet<String>> = BTreeMap::new();
        let mut own_query = world.query_filtered::<(&NetViewer, &Name), Without<RetiredEntity>>();
        for (viewer, name) in own_query.iter(world) {
            must.entry(viewer.client_id)
                .or_default()
                .insert(name.as_str().to_string());
        }
        for (name, owner) in &private {
            must.entry(*owner).or_default().insert(name.clone());
        }
        let radius = world
            .get_resource::<NetInterestRadius>()
            .copied()
            .unwrap_or_default()
            .0;
        Self {
            private,
            zoned,
            viewers,
            must,
            radius,
        }
    }

    /// The entities that must reach client `id` whenever they change.
    fn must_for(&self, id: ConnectionId) -> BTreeSet<&str> {
        self.must
            .get(&id)
            .map(|names| names.iter().map(String::as_str).collect())
            .unwrap_or_default()
    }
}

/// Where each entity of a broadcast is, for priority by distance: bodies at their pose, other
/// entities at their zoned position when they have one.
fn entity_positions(state: &ReplicatedState, interest: &InterestPicture) -> BTreeMap<String, Vec3> {
    let mut positions: BTreeMap<String, Vec3> = interest
        .zoned
        .iter()
        .map(|(name, (_, position, _))| (name.clone(), *position))
        .collect();
    for body in &state.bodies {
        positions.insert(body.name.clone(), body.translation);
    }
    positions
}

/// Who may get an entity of a broadcast (decided once per broadcast, not per client): only its
/// owner when private (`NetPrivateTo`), and only viewers in its zone near it (or anywhere in it when
/// zone-wide) when zoned; both rules apply to an entity that is both.
struct Audience<'a> {
    private: Option<ConnectionId>,
    /// Zone, position, zone-wide.
    zoned: Option<(&'a str, Vec3, bool)>,
}

/// Each entity of one broadcast with its audience, and which entity every body and module state
/// belongs to (crawler phase 6: with 32 clients the per-client name lookups took about 8 ms a
/// broadcast).
struct Audiences<'a> {
    names: Vec<&'a str>,
    audiences: Vec<Audience<'a>>,
    body_entity: Vec<usize>,
    state_entity: Vec<usize>,
}

impl<'a> Audiences<'a> {
    fn of(state: &'a PreparedState, interest: &'a InterestPicture) -> Self {
        let mut index: BTreeMap<&'a str, usize> = BTreeMap::new();
        let mut names = Vec::new();
        let mut entity_of = |name: &'a str| {
            *index.entry(name).or_insert_with(|| {
                names.push(name);
                names.len() - 1
            })
        };
        let body_entity = state
            .bodies
            .iter()
            .map(|body| entity_of(&body.wire.name))
            .collect();
        let state_entity = state
            .states
            .iter()
            .map(|value| entity_of(&value.value.entity))
            .collect();
        let audiences = names
            .iter()
            .map(|name| Audience {
                private: interest.private.get(*name).copied(),
                zoned: interest
                    .zoned
                    .get(*name)
                    .map(|(zone, position, zone_wide)| (zone.as_str(), *position, *zone_wide)),
            })
            .collect();
        Self {
            names,
            audiences,
            body_entity,
            state_entity,
        }
    }

    /// The part of `state` client `id` may see (module docs), and the zoned entities in it (`seen`
    /// next time: an entity a client already sees stays a little beyond the radius).
    fn view(
        &self,
        state: &'a PreparedState,
        interest: &InterestPicture,
        id: ConnectionId,
        seen: &BTreeSet<String>,
    ) -> (StateView<'a>, BTreeSet<String>) {
        let viewer = interest
            .viewers
            .get(&id)
            .map(|(zone, position)| (zone.as_str(), *position));
        let mut now_seen = BTreeSet::new();
        let visible: Vec<bool> = self
            .audiences
            .iter()
            .zip(&self.names)
            .map(|(audience, name)| {
                if audience.private.is_some_and(|owner| owner != id) {
                    return false;
                }
                let Some((zone, position, zone_wide)) = audience.zoned else {
                    return true;
                };
                let radius = if zone_wide { None } else { interest.radius };
                let shown =
                    is_interesting(Some((zone, position)), viewer, radius, seen.contains(*name));
                if shown {
                    now_seen.insert((*name).to_string());
                }
                shown
            })
            .collect();
        let view = StateView {
            bodies: state
                .bodies
                .iter()
                .zip(&self.body_entity)
                .filter(|(_, entity)| visible[**entity])
                .map(|(body, _)| body)
                .collect(),
            states: state
                .states
                .iter()
                .zip(&self.state_entity)
                .filter(|(_, entity)| visible[**entity])
                .map(|(value, _)| value)
                .collect(),
        };
        (view, now_seen)
    }
}

/// Names of the entities whose module states go to one client only (`NetPrivateTo`), and that
/// client.
fn private_entities(world: &mut World) -> BTreeMap<String, ConnectionId> {
    let mut private = world.query_filtered::<(&Name, &NetPrivateTo), Without<RetiredEntity>>();
    private
        .iter(world)
        .map(|(name, to)| (name.as_str().to_string(), to.client_id))
        .collect()
}

/// The module states to broadcast: all of them, except values too large for one datagram, which
/// are reported (an error and a failed script) and never sent.
fn sendable_module_states(world: &mut World) -> Vec<ModuleState> {
    let mut states = read_module_states(world);
    let mut too_large = Vec::new();
    states.retain(|state| {
        let size = encoded_size(state);
        if size > MAX_MODULE_STATE_BYTES {
            too_large.push(format!(
                "net state `{}` of `{}` takes {size} bytes, more than {MAX_MODULE_STATE_BYTES}, \
                 and is not sent; split it over several components or entities",
                state.id, state.entity
            ));
        }
        size <= MAX_MODULE_STATE_BYTES
    });
    world.resource_mut::<NetServer>().oversized_states += too_large.len() as u64;
    for message in too_large {
        error!("{message}");
        fail_running_script(world, message);
    }
    states
}

/// Tells each client that sent inputs how early they arrived.
fn send_timing_reports(world: &mut World, transport: &mut dyn ServerTransport) {
    let mut server = world.resource_mut::<NetServer>();
    let server = &mut *server;
    for (id, state) in &mut server.connections {
        let Some(report) = state.timing.take() else {
            continue;
        };
        if !server.known.contains(id) {
            continue;
        }
        let bytes = wire::encode_server_message(&ServerMessage::Timing {
            slack: report.slack,
            oldest_tick: report.oldest_tick,
        });
        server.stats.bytes_sent += bytes.len() as u64;
        transport.send(*id, bytes);
    }
}
