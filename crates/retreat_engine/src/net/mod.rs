//! Networking core: server-authoritative simulation with client-side prediction (FRAMEWORK.md §12).
//!
//! **Model.** Server and clients run the same fixed-tick simulation. A *tick number* labels the n-th
//! simulated tick on every machine. A client starts `round trip + margin` ticks ahead of the server, so
//! an input it makes for tick `n` reaches the server before the server simulates tick `n` (if the link
//! allows; `server.rs` counts inputs that arrive late). Inputs are command lines (everything is a
//! command), run just before the tick; the server only runs commands it has been told to allow.
//!
//! **Where the code lives.** The server and the client are resources plus systems inside the simulation's
//! own `World` (`server.rs`, `client.rs`: `install_server`, `install_client`), running in `FixedFirst` and
//! `FixedLast`, so a real app and the in-process harness (`harness.rs`, driven by `simulate_tick`) run the
//! same code. Messages are encoded by `wire.rs` (a version byte plus postcard) and move over a transport
//! (`transport.rs`: the traits and an in-process loopback; native WebTransport lives in the platform layer).
//!
//! **Prediction.** A client applies its own inputs at once and keeps a history (physics snapshot, body
//! states and inputs) per tick. When the server's state for tick `s` arrives, the client compares it with
//! its own state at `s`. On a mismatch it restores its snapshot of `s`, writes the server's body states
//! over it, creates bodies it did not know, and replays its inputs for ticks `s+1..` up to its present.
//! The server is always right; clients only guess ahead.
//!
//! **Module state.** `NetState` components (`module_state.rs`) travel and roll back with the bodies.
//!
//! **Limits.** Bodies created from server state start with zero velocity until the next correction; a body
//! despawned directly inside the history window refuses the rollback (remove bodies with
//! `RemovePhysicsBody`, see `retired_bodies.rs`);
//! a state message must fit one datagram (about 1200 bytes).

pub mod body_state;
pub mod client;
pub mod commands;
pub mod harness;
pub mod input_resend;
pub mod interest_grid;
pub mod lag_compensation;
pub mod limits;
pub mod link;
pub mod module_state;
pub mod quantize;
pub mod server;
pub mod state_delta;
pub mod tick_pacing;
pub mod tick_time;
pub mod transport;
pub mod wire;

use bevy::app::FixedMain;
use bevy::prelude::*;
use bevy::time::TimeUpdateStrategy;
use body_state::BodyState;
use module_state::ModuleState;
use serde::{Deserialize, Serialize};

/// Largest distance (world units) between predicted and server positions that still counts as
/// "the same".
pub const POSITION_TOLERANCE: f32 = 1.0e-3;
/// Largest velocity difference that still counts as "the same".
pub const VELOCITY_TOLERANCE: f32 = 1.0e-2;
/// Most bodies in one state message: a body takes 85 to 100 bytes (more with very long names), a datagram
/// holds about 1200, so 8 leaves room for names up to about 40 characters.
pub const MAX_BODIES_PER_STATE_MESSAGE: usize = 8;
/// A client keeps this many ticks of history at most.
pub const MAX_HISTORY_TICKS: u64 = crate::ROLLBACK_WINDOW_TICKS;

/// What a client sends.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub enum ClientMessage {
    /// Asks to join; the server answers with `Welcome` carrying the same `nonce`. `token` is whatever
    /// the platform gave the client to prove who it is; only the server's `NetIdentityCheck` reads it.
    Hello { nonce: u32, token: Option<String> },
    /// The client's message of tick `tick` (one per simulated tick; the server measures timing
    /// from it), the number of its newest input with command lines (`newest`, 0 before the first)
    /// and a run of consecutive inputs the server has not acknowledged yet, as many as fit one
    /// datagram (`entries`; see `input_resend.rs`). A datagram can be lost, so an input is sent
    /// again until a `State` says the server has it (`inputs_received`); the server runs each
    /// input once, in number order. (Who sent it is the connection, never a field the client
    /// could forge.)
    ///
    /// `full_wanted` is not 0 while the client's copy of the state is out of step with the server's
    /// (`state_delta.rs` roster): the tick of the state that showed it. The server answers each new
    /// value with one full state.
    Input {
        tick: u64,
        newest: u64,
        entries: Vec<InputEntry>,
        full_wanted: u64,
    },
}

/// The command lines of one client tick (see `ClientMessage::Input`).
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct InputEntry {
    /// The input's number: 1 for a client's first input with lines, then one more each.
    pub seq: u64,
    pub tick: u64,
    pub lines: Vec<String>,
}

/// What the server sends.
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub enum ServerMessage {
    /// The answer to `Hello`: the client's id and the server's last simulated tick.
    Welcome {
        nonce: u32,
        client_id: u32,
        tick: u64,
    },
    /// How early this client's inputs arrived lately (see `tick_pacing.rs`): the smallest `slack`
    /// (input tick minus the server's next tick; negative is late) and the oldest input tick
    /// measured.
    Timing { slack: i64, oldest_tick: u64 },
    /// The state of the physics bodies after the server simulated `tick`: everything the client
    /// should hold when `full`, otherwise what changed and fitted the client's send budget (see
    /// `state_delta.rs`). Bodies are quantized (`quantize.rs`).
    ///
    /// `states` is the module state (`NetState` components), listed like the bodies. `removed`
    /// names keys that left the client's view, `deferred` tags entities whose changes were held
    /// back, `roster` folds the hashes of everything the client should hold afterwards.
    ///
    /// A state is cut into chunks (at most [`MAX_BODIES_PER_STATE_MESSAGE`] bodies and about
    /// [`state_delta::MAX_STATE_PAYLOAD_BYTES`] bytes each) so that every message fits one
    /// datagram: chunk `chunk` of `chunks` (counted from 0 and 1). The client uses a tick only when
    /// all of its chunks arrived.
    State {
        tick: u64,
        /// The highest tick of this client's inputs the server has run (0 before the first): a
        /// predicted spawn that is still missing after it was refused (`spawn_predicted`).
        input_tick: u64,
        /// The number (`InputEntry::seq`) up to which the server has every input of this client
        /// (0 before the first), so the client stops sending them (see `input_resend.rs`).
        inputs_received: u64,
        full: bool,
        roster: u32,
        chunk: u16,
        chunks: u16,
        bodies: Vec<state_delta::SentBody>,
        states: Vec<ModuleState>,
        removed: Vec<state_delta::RemovedKey>,
        deferred: Vec<u16>,
    },
}

/// Makes `app` step exactly one fixed tick per `update`, and runs the first update (which starts
/// Bevy's clock and simulates no tick). Call it after adding every plugin.
pub fn prepare_simulation_app(app: &mut App) {
    app.insert_resource(TimeUpdateStrategy::FixedTimesteps(1));
    app.finish();
    app.cleanup();
    app.update();
}

/// Simulates exactly one fixed tick of `world` without running a frame: advances the fixed clock by one
/// timestep and runs the `FixedMain` schedule (the same schedules a frame runs for a tick). This is how
/// the net code steps a simulation, so the server, the clients and a client's replays all use one code
/// path, and so a correction can replay ticks from inside a system (a full `App::update` cannot nest).
///
/// Do not call it from inside `FixedMain` itself (the schedule is already running).
pub fn simulate_tick(world: &mut World) {
    let timestep = world.resource::<Time<Fixed>>().timestep();
    world.resource_mut::<Time<Fixed>>().advance_by(timestep);
    let fixed_time = world.resource::<Time<Fixed>>().as_generic();
    *world.resource_mut::<Time>() = fixed_time;
    world.run_schedule(FixedMain);
    let virtual_time = world.resource::<Time<Virtual>>().as_generic();
    *world.resource_mut::<Time>() = virtual_time;
}

/// The angle (radians) between two rotations, exact for small angles. `Quat::angle_between` (an
/// `acos` of a dot product in `f32`) cannot tell angles below about 7e-4 rad from 0 or from each
/// other, which is the size of the 1e-3 tolerance: found by the quantization tests (scaling plan
/// S3), where equal-within-1e-4 rotations measured up to 1.2e-3 apart.
pub fn rotation_angle(left: Quat, right: Quat) -> f32 {
    let difference = left.inverse() * right;
    2.0 * difference.xyz().length().min(1.0).asin()
}

/// True when two body states are the same within the tolerances (name and description must match;
/// sleeping is ignored: it follows from the motion).
pub fn states_match(left: &BodyState, right: &BodyState) -> bool {
    left.name == right.name
        && left.description == right.description
        && left.synced == right.synced
        && left.translation.distance(right.translation) <= POSITION_TOLERANCE
        && rotation_angle(left.rotation, right.rotation) <= POSITION_TOLERANCE
        && left.linear_velocity.distance(right.linear_velocity) <= VELOCITY_TOLERANCE
        && left.angular_velocity.distance(right.angular_velocity) <= VELOCITY_TOLERANCE
}

/// True when two lists (sorted by name) describe the same bodies within the tolerances.
pub fn state_lists_match(left: &[BodyState], right: &[BodyState]) -> bool {
    left.len() == right.len()
        && left
            .iter()
            .zip(right)
            .all(|(left, right)| states_match(left, right))
}
