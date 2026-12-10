//! The platform adapter (FRAMEWORK.md §7): how a game **server** reports facts to the platform
//! (Retreat-Website's server-to-server API, `WEBSITE_SPEC.md` §5.2). A generic capability of every
//! game (the user's rule, 2026-12-09: engine and module changes are generic capabilities, never for
//! one game): one [`PlatformCall`] per endpoint of that API, knowing no game. Games never change a
//! balance or move an item between players; they declare their item types and boards, say "player
//! P obtained / used an item" and "player P reached score V", and may list a player's items. The
//! platform validates everything.
//!
//! - [`PlatformLink`] (resource, always present): `submit` a [`PlatformCall`]; it never blocks. The
//!   engine sends it on a worker thread and writes a [`PlatformReplied`] message when the platform
//!   answered (or the call failed for good). [`PlatformLink::is_linked`] says whether a real
//!   platform is configured: only a server started with `RETREAT_PLATFORM_URL` and
//!   `RETREAT_PLATFORM_KEY` is (the engine's native backend; a browser or client never is, so the
//!   browser never calls the economic API).
//! - Every write carries an idempotency key the caller builds from facts that name the event once
//!   (e.g. `<run id>/match-<n>/<player id>`); [`PlatformLink::run_id`] differs on every server start,
//!   so a match number reused after a restart is a new event. The backend retries a failed send with
//!   the same key, so a lost answer never grants twice.
//! - Player ids are the platform's own (from the identity check), never the account id.
//! - [`PlatformStats`] counts calls; `platform.status` logs it and `assert.platform_replies <kind>
//!   <ok at least>` checks it (engine commands).
//!
//! Without a platform the default backend answers every call with the error `no_platform` (debug
//! log only), so modules never need to check before submitting.

use std::sync::{Arc, Mutex};

use bevy::prelude::*;

/// One item type a game declares (`POST /api/v1/game/item-types`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PlatformItemType {
    /// `^[a-z][a-z0-9_]*$`, at most 40 characters (the platform checks it).
    pub type_key: String,
    /// Shown on the website, 1-60 characters.
    pub name: String,
    /// Whether players may list items of this type on the marketplace.
    pub tradable: bool,
}

/// Which way a board ranks (`order` of `POST /api/v1/game/boards`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PlatformBoardOrder {
    HigherIsBetter,
    LowerIsBetter,
}

impl PlatformBoardOrder {
    /// The platform's name of the order.
    pub fn wire_name(self) -> &'static str {
        match self {
            Self::HigherIsBetter => "higher_is_better",
            Self::LowerIsBetter => "lower_is_better",
        }
    }
}

/// Over which time a board ranks (`scope` of `POST /api/v1/game/boards`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PlatformBoardScope {
    AllTime,
    /// ISO weeks (the platform starts a new ranking every Monday, UTC).
    Weekly,
}

impl PlatformBoardScope {
    /// The platform's name of the scope.
    pub fn wire_name(self) -> &'static str {
        match self {
            Self::AllTime => "all_time",
            Self::Weekly => "weekly",
        }
    }
}

/// One ranking board a game declares (`POST /api/v1/game/boards`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PlatformBoard {
    /// `^[a-z][a-z0-9_]*$`, at most 40 characters (the platform checks it).
    pub board_key: String,
    /// Shown on the game's page.
    pub name: String,
    pub order: PlatformBoardOrder,
    pub scope: PlatformBoardScope,
    /// Inclusive bounds of a reported value (the platform refuses others).
    pub min_value: i64,
    pub max_value: i64,
}

/// A call to the platform. Each kind is one server-to-server endpoint; every write is idempotent
/// (by `schema_version` for declarations, by `idempotency_key` otherwise).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PlatformCall {
    /// Declare or update item types (`POST /api/v1/game/item-types`; the same version with the same
    /// content is a retry; a change needs a higher version).
    DeclareItemTypes {
        schema_version: u32,
        types: Vec<PlatformItemType>,
    },
    /// "Player `player_id` obtained one item of type `type_key`" (`POST /api/v1/game/items/grant`).
    /// `attributes` is a JSON object as text (at most 4096 bytes; `None` is `{}`), kept by the
    /// platform with the item and shown to the game when it lists items.
    GrantItem {
        player_id: String,
        type_key: String,
        idempotency_key: String,
        attributes: Option<String>,
    },
    /// "Player `player_id` used or destroyed item `item_id`" (`POST /api/v1/game/items/consume`).
    ConsumeItem {
        player_id: String,
        item_id: i64,
        idempotency_key: String,
    },
    /// The items player `player_id` holds in this game (`GET /api/v1/game/items?player=`); the
    /// answer is the platform's JSON list.
    ListItems { player_id: String },
    /// Declare or update ranking boards (`POST /api/v1/game/boards`; versioned like item types).
    DeclareBoards {
        schema_version: u32,
        boards: Vec<PlatformBoard>,
    },
    /// "Player `player_id` reached `value` on board `board_key`" (`POST /api/v1/game/scores`; the
    /// platform keeps each player's best).
    ReportScore {
        player_id: String,
        board_key: String,
        value: i64,
        idempotency_key: String,
    },
}

impl PlatformCall {
    /// A short name of the kind (used by stats and commands): one of [`PLATFORM_CALL_KINDS`].
    pub fn kind(&self) -> &'static str {
        match self {
            Self::DeclareItemTypes { .. } => PLATFORM_KIND_DECLARE_ITEM_TYPES,
            Self::GrantItem { .. } => PLATFORM_KIND_GRANT_ITEM,
            Self::ConsumeItem { .. } => PLATFORM_KIND_CONSUME_ITEM,
            Self::ListItems { .. } => PLATFORM_KIND_LIST_ITEMS,
            Self::DeclareBoards { .. } => PLATFORM_KIND_DECLARE_BOARDS,
            Self::ReportScore { .. } => PLATFORM_KIND_REPORT_SCORE,
        }
    }
}

/// [`PlatformCall::kind`] of an item type declaration.
pub const PLATFORM_KIND_DECLARE_ITEM_TYPES: &str = "declare_item_types";
/// [`PlatformCall::kind`] of a grant.
pub const PLATFORM_KIND_GRANT_ITEM: &str = "grant_item";
/// [`PlatformCall::kind`] of a consume.
pub const PLATFORM_KIND_CONSUME_ITEM: &str = "consume_item";
/// [`PlatformCall::kind`] of an item listing.
pub const PLATFORM_KIND_LIST_ITEMS: &str = "list_items";
/// [`PlatformCall::kind`] of a board declaration.
pub const PLATFORM_KIND_DECLARE_BOARDS: &str = "declare_boards";
/// [`PlatformCall::kind`] of a score report.
pub const PLATFORM_KIND_REPORT_SCORE: &str = "report_score";
/// Every call kind (commands check their argument against it).
pub const PLATFORM_CALL_KINDS: [&str; 6] = [
    PLATFORM_KIND_DECLARE_ITEM_TYPES,
    PLATFORM_KIND_GRANT_ITEM,
    PLATFORM_KIND_CONSUME_ITEM,
    PLATFORM_KIND_LIST_ITEMS,
    PLATFORM_KIND_DECLARE_BOARDS,
    PLATFORM_KIND_REPORT_SCORE,
];

/// Why a call failed: the platform's refusal code (e.g. `player_unknown`, `server_key_revoked`) or
/// the backend's own (`no_platform`, `platform_unreachable`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PlatformError {
    pub code: String,
    pub message: String,
}

/// The backend's error when no platform is configured.
pub const PLATFORM_ERROR_NO_PLATFORM: &str = "no_platform";

/// A finished call: the platform's JSON answer, or why it failed.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PlatformReply {
    pub call: PlatformCall,
    pub outcome: Result<String, PlatformError>,
}

/// Written by the engine (in `PreUpdate`) for every finished call.
#[derive(Message, Debug, Clone, PartialEq, Eq)]
pub struct PlatformReplied(pub PlatformReply);

/// Where calls go. The engine's native backend sends HTTP on a worker thread; tests use
/// [`RecordingPlatform`]. `submit` must not block; `take_replies` hands over finished calls once.
pub trait PlatformBackend: Send + Sync {
    fn submit(&self, call: PlatformCall);
    fn take_replies(&self) -> Vec<PlatformReply>;
    /// True for a real platform (the default backend says false).
    fn is_linked(&self) -> bool;
}

/// The platform adapter (see the module docs).
#[derive(Resource)]
pub struct PlatformLink {
    backend: Box<dyn PlatformBackend>,
    run_id: String,
}

impl PlatformLink {
    pub fn new(backend: impl PlatformBackend + 'static, run_id: impl Into<String>) -> Self {
        Self {
            backend: Box::new(backend),
            run_id: run_id.into(),
        }
    }

    /// Sends `call` (never blocks). The answer arrives as a [`PlatformReplied`] message.
    pub fn submit(&self, call: PlatformCall) {
        self.backend.submit(call);
    }

    /// Finished calls since the last time (the engine calls this; modules read the messages).
    pub fn take_replies(&self) -> Vec<PlatformReply> {
        self.backend.take_replies()
    }

    /// True when a real platform is configured (a server with `RETREAT_PLATFORM_URL`).
    pub fn is_linked(&self) -> bool {
        self.backend.is_linked()
    }

    /// Differs on every server start; part of idempotency keys of per-run events.
    pub fn run_id(&self) -> &str {
        &self.run_id
    }
}

impl Default for PlatformLink {
    fn default() -> Self {
        Self::new(NoPlatform::default(), "no-platform")
    }
}

/// The default backend: every call fails with `no_platform`.
#[derive(Default)]
pub struct NoPlatform {
    replies: Mutex<Vec<PlatformReply>>,
}

impl PlatformBackend for NoPlatform {
    fn submit(&self, call: PlatformCall) {
        debug!(
            "platform: no platform is configured; `{}` not sent",
            call.kind()
        );
        self.replies.lock().expect("platform replies").push(PlatformReply {
            call,
            outcome: Err(PlatformError {
                code: PLATFORM_ERROR_NO_PLATFORM.to_string(),
                message: "no platform is configured (a server needs RETREAT_PLATFORM_URL and RETREAT_PLATFORM_KEY)".to_string(),
            }),
        });
    }

    fn take_replies(&self) -> Vec<PlatformReply> {
        std::mem::take(&mut *self.replies.lock().expect("platform replies"))
    }

    fn is_linked(&self) -> bool {
        false
    }
}

/// A linked backend for tests: records every call and answers each with `{}`.
#[derive(Clone, Default)]
pub struct RecordingPlatform {
    /// Every submitted call, oldest first.
    pub calls: Arc<Mutex<Vec<PlatformCall>>>,
    replies: Arc<Mutex<Vec<PlatformReply>>>,
}

impl PlatformBackend for RecordingPlatform {
    fn submit(&self, call: PlatformCall) {
        self.calls.lock().expect("calls").push(call.clone());
        self.replies.lock().expect("replies").push(PlatformReply {
            call,
            outcome: Ok("{}".to_string()),
        });
    }

    fn take_replies(&self) -> Vec<PlatformReply> {
        std::mem::take(&mut *self.replies.lock().expect("replies"))
    }

    fn is_linked(&self) -> bool {
        true
    }
}

/// Counts of finished calls per kind (written by the engine).
#[derive(Resource, Default, Debug, Clone, PartialEq, Eq)]
pub struct PlatformStats {
    /// `(kind, ok, failed)` per kind that finished at least once.
    pub by_kind: Vec<(String, u64, u64)>,
}

impl PlatformStats {
    /// Counts one finished call.
    pub fn record(&mut self, reply: &PlatformReply) {
        let kind = reply.call.kind();
        let index = match self.by_kind.iter().position(|(k, _, _)| k == kind) {
            Some(index) => index,
            None => {
                self.by_kind.push((kind.to_string(), 0, 0));
                self.by_kind.len() - 1
            }
        };
        if reply.outcome.is_ok() {
            self.by_kind[index].1 += 1;
        } else {
            self.by_kind[index].2 += 1;
        }
    }

    /// `(ok, failed)` of a kind.
    pub fn of_kind(&self, kind: &str) -> (u64, u64) {
        self.by_kind
            .iter()
            .find(|(k, _, _)| k == kind)
            .map(|(_, ok, failed)| (*ok, *failed))
            .unwrap_or((0, 0))
    }
}

/// Registers the platform contract (the link, its stats and the reply message). The engine calls
/// it; a module's tests call it too.
pub fn add_platform_contract(app: &mut App) {
    app.init_resource::<PlatformLink>()
        .init_resource::<PlatformStats>()
        .add_message::<PlatformReplied>();
}

#[cfg(test)]
mod tests {
    use super::*;

    fn grant() -> PlatformCall {
        PlatformCall::GrantItem {
            player_id: "p_1".to_string(),
            type_key: "token".to_string(),
            idempotency_key: "k".to_string(),
            attributes: None,
        }
    }

    #[test]
    fn without_a_platform_every_call_fails_with_no_platform_and_is_not_linked() {
        let link = PlatformLink::default();
        assert!(!link.is_linked());
        link.submit(grant());
        let replies = link.take_replies();
        assert_eq!(replies.len(), 1);
        assert_eq!(
            replies[0].outcome.as_ref().unwrap_err().code,
            PLATFORM_ERROR_NO_PLATFORM
        );
        assert!(link.take_replies().is_empty(), "handed over once");
    }

    #[test]
    fn stats_count_ok_and_failed_per_kind() {
        let mut stats = PlatformStats::default();
        let ok = PlatformReply {
            call: grant(),
            outcome: Ok("{}".to_string()),
        };
        let failed = PlatformReply {
            call: grant(),
            outcome: Err(PlatformError {
                code: "player_unknown".to_string(),
                message: String::new(),
            }),
        };
        stats.record(&ok);
        stats.record(&ok);
        stats.record(&failed);
        assert_eq!(stats.of_kind(PLATFORM_KIND_GRANT_ITEM), (2, 1));
        assert_eq!(stats.of_kind(PLATFORM_KIND_DECLARE_ITEM_TYPES), (0, 0));
    }
}
