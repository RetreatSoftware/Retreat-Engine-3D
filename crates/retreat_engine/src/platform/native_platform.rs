//! The platform adapter's native backend (contract `retreat_engine_api::PlatformLink`; decided
//! 2026-12-09, Retreat-Website build step 8): a game **server** talks to Retreat-Website's
//! server-to-server API (`WEBSITE_SPEC.md` §5.2) over HTTP with the game's server key.
//!
//! - Configured only by the environment of a server process: `RETREAT_PLATFORM_URL` (the website,
//!   e.g. `http://127.0.0.1:8080`) and `RETREAT_PLATFORM_KEY` (the game's server key, made with
//!   `retreat_site owner site.owner.server_key_create <game slug>`; never in a file of a repository).
//!   Without the URL nothing changes: the default `NoPlatform` and `AcceptEveryone` stay.
//! - One worker thread sends every request with `ureq` (blocking there, never on the simulation
//!   thread). A request that could not be sent, or got 429 or 5xx, is sent again with the **same
//!   idempotency key** after 0.5, 1, 2, 4 and 8 s, so a lost answer never grants twice.
//! - [`PlatformIdentityCheck`] is the server's `NetIdentityCheck`: at a hello it starts
//!   `POST /api/v1/game/verify-token` and answers `Pending` until the platform answered, then
//!   `Allow { player_id }` (the platform's per-game id) or `Deny` with the platform's refusal code.
//! - The browser has no backend: a page never holds the key nor calls the economic API.

use std::collections::HashMap;
use std::sync::mpsc::{Sender, channel};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use bevy::prelude::*;
use retreat_engine_api::serde_json::{self, Value, json};
use retreat_engine_api::{
    NetIdentity, NetIdentityCheck, NetIdentityDecision, NetIdentityRequest, PlatformBackend,
    PlatformCall, PlatformError, PlatformLink, PlatformReply,
};

/// The website's address (environment variable of a server process).
pub(crate) const PLATFORM_URL_VARIABLE: &str = "RETREAT_PLATFORM_URL";
/// The game's server key (environment variable of a server process; never committed).
pub(crate) const PLATFORM_KEY_VARIABLE: &str = "RETREAT_PLATFORM_KEY";
/// Waits before each resend of a request that could not be sent or got 429/5xx.
const RETRY_DELAYS_MS: [u64; 5] = [500, 1000, 2000, 4000, 8000];
/// Longest one HTTP request may take.
const REQUEST_TIMEOUT: Duration = Duration::from_secs(10);
/// Error code of a request that never got an answer after every retry.
const ERROR_UNREACHABLE: &str = "platform_unreachable";

/// Where the platform is and the key to use.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct PlatformConfig {
    /// Without a trailing `/`.
    pub base_url: String,
    pub server_key: String,
}

/// The platform configuration from the two variables' values: `None` without a URL (no platform),
/// an error when the URL is set but the key is missing or either is malformed. Pure.
pub(crate) fn platform_config_from(
    url: Option<String>,
    key: Option<String>,
) -> Result<Option<PlatformConfig>, String> {
    let Some(url) = url.filter(|url| !url.trim().is_empty()) else {
        return Ok(None);
    };
    let url = url.trim().trim_end_matches('/').to_string();
    if !(url.starts_with("http://") || url.starts_with("https://")) {
        return Err(format!(
            "{PLATFORM_URL_VARIABLE} must start with http:// or https://, got `{url}`"
        ));
    }
    let key = key.map(|key| key.trim().to_string()).unwrap_or_default();
    if key.is_empty() {
        return Err(format!(
            "{PLATFORM_URL_VARIABLE} is set but {PLATFORM_KEY_VARIABLE} is not: set it to the game's server key \
             (`retreat_site owner site.owner.server_key_create <game slug>` prints one)"
        ));
    }
    Ok(Some(PlatformConfig {
        base_url: url,
        server_key: key,
    }))
}

/// The HTTP request of a call (one per endpoint of the website's game API). Pure.
pub(crate) fn request_of(call: &PlatformCall) -> PlatformRequest {
    match call {
        PlatformCall::DeclareItemTypes {
            schema_version,
            types,
        } => PlatformRequest::post(
            "/api/v1/game/item-types",
            json!({
                "schema_version": schema_version,
                "types": types.iter().map(|t| json!({
                    "type_key": t.type_key, "name": t.name, "tradable": t.tradable,
                })).collect::<Vec<_>>(),
            }),
        ),
        PlatformCall::GrantItem {
            player_id,
            type_key,
            idempotency_key,
            attributes,
        } => {
            let mut body = json!({
                "player_id": player_id, "type_key": type_key, "idempotency_key": idempotency_key,
            });
            if let Some(attributes) = attributes {
                // Not JSON: sent as a string, so the platform refuses it with its own message.
                body["attributes"] = serde_json::from_str(attributes)
                    .unwrap_or_else(|_| Value::String(attributes.clone()));
            }
            PlatformRequest::post("/api/v1/game/items/grant", body)
        }
        PlatformCall::ConsumeItem {
            player_id,
            item_id,
            idempotency_key,
        } => PlatformRequest::post(
            "/api/v1/game/items/consume",
            json!({ "player_id": player_id, "item_id": item_id, "idempotency_key": idempotency_key }),
        ),
        PlatformCall::ListItems { player_id } => PlatformRequest {
            method: PlatformMethod::Get,
            path: format!("/api/v1/game/items?player={}", query_escape(player_id)),
            body: None,
        },
        PlatformCall::DeclareBoards {
            schema_version,
            boards,
        } => PlatformRequest::post(
            "/api/v1/game/boards",
            json!({
                "schema_version": schema_version,
                "boards": boards.iter().map(|b| json!({
                    "board_key": b.board_key, "name": b.name, "order": b.order.wire_name(),
                    "scope": b.scope.wire_name(), "min_value": b.min_value, "max_value": b.max_value,
                })).collect::<Vec<_>>(),
            }),
        ),
        PlatformCall::ReportScore {
            player_id,
            board_key,
            value,
            idempotency_key,
        } => PlatformRequest::post(
            "/api/v1/game/scores",
            json!({
                "player_id": player_id, "board_key": board_key, "value": value,
                "idempotency_key": idempotency_key,
            }),
        ),
    }
}

/// HTTP method of a platform request.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum PlatformMethod {
    Get,
    Post,
}

/// One HTTP request to the platform (pure description; the worker sends it).
#[derive(Debug, Clone, PartialEq)]
pub(crate) struct PlatformRequest {
    pub(crate) method: PlatformMethod,
    /// Path and query, appended to the platform URL.
    pub(crate) path: String,
    /// JSON body of a POST.
    pub(crate) body: Option<Value>,
}

impl PlatformRequest {
    fn post(path: &str, body: Value) -> Self {
        Self {
            method: PlatformMethod::Post,
            path: path.to_string(),
            body: Some(body),
        }
    }
}

/// Percent-encodes a query value (everything but unreserved characters). Pure.
pub(crate) fn query_escape(value: &str) -> String {
    let mut out = String::new();
    for byte in value.bytes() {
        if byte.is_ascii_alphanumeric() || b"-._~".contains(&byte) {
            out.push(byte as char);
        } else {
            out.push_str(&format!("%{byte:02X}"));
        }
    }
    out
}

/// Whether an HTTP status is worth sending the same request again (429, 5xx). Pure.
pub(crate) fn status_is_retryable(status: u16) -> bool {
    status == 429 || status >= 500
}

/// The platform's refusal in an error answer (`{"error": {"code", "message"}}`); a body without one
/// gives `http_<status>`. Pure.
pub(crate) fn error_of(status: u16, body: &str) -> PlatformError {
    let parsed: Option<Value> = serde_json::from_str(body).ok();
    let error = parsed.as_ref().and_then(|value| value.get("error"));
    let code = error
        .and_then(|error| error.get("code"))
        .and_then(Value::as_str);
    let message = error
        .and_then(|error| error.get("message"))
        .and_then(Value::as_str);
    match code {
        Some(code) => PlatformError {
            code: code.to_string(),
            message: message.unwrap_or_default().to_string(),
        },
        None => PlatformError {
            code: format!("http_{status}"),
            message: format!("the platform answered HTTP {status}: {}", first_chars(body)),
        },
    }
}

/// The identity decision of a verify-token answer. Pure.
pub(crate) fn decision_of_verify(outcome: Result<String, PlatformError>) -> NetIdentityDecision {
    match outcome {
        Ok(body) => {
            let value: Option<Value> = serde_json::from_str(&body).ok();
            let player = value
                .as_ref()
                .filter(|value| value.get("result").and_then(Value::as_str) == Some("allow"))
                .and_then(|value| value.get("player_id"))
                .and_then(Value::as_str);
            match player {
                Some(player_id) if !player_id.is_empty() => NetIdentityDecision::Allow {
                    player_id: player_id.to_string(),
                },
                _ => NetIdentityDecision::Deny {
                    reason: format!(
                        "verify-token answered without a player id: {}",
                        first_chars(&body)
                    ),
                },
            }
        }
        Err(error) => NetIdentityDecision::Deny {
            reason: describe_refusal(&error),
        },
    }
}

/// A refusal for the log, with what to do when the server's own key is the problem. Pure.
pub(crate) fn describe_refusal(error: &PlatformError) -> String {
    let hint = if error.code.starts_with("server_key_") {
        format!(
            " (this server's key was refused: make a new one with `retreat_site owner \
             site.owner.server_key_create <game slug>` and restart with {PLATFORM_KEY_VARIABLE})"
        )
    } else {
        String::new()
    };
    format!("{}: {}{hint}", error.code, error.message)
}

fn first_chars(text: &str) -> String {
    text.chars().take(200).collect()
}

/// Sends requests to the platform (blocking: used only on the worker thread).
struct PlatformClient {
    config: PlatformConfig,
    agent: ureq::Agent,
}

impl PlatformClient {
    fn new(config: PlatformConfig) -> Self {
        let agent = ureq::Agent::config_builder()
            .http_status_as_error(false)
            .timeout_global(Some(REQUEST_TIMEOUT))
            .build()
            .into();
        Self { config, agent }
    }

    /// POSTs `body` to `path` (see [`Self::send`]).
    fn post(&self, path: &str, body: &Value) -> Result<String, PlatformError> {
        self.send(&PlatformRequest::post(path, body.clone()))
    }

    /// Sends `request`, resending on transport errors, 429 and 5xx.
    fn send(&self, request: &PlatformRequest) -> Result<String, PlatformError> {
        let url = format!("{}{}", self.config.base_url, request.path);
        let authorization = format!("Bearer {}", self.config.server_key);
        let text = request.body.as_ref().map(Value::to_string);
        let mut last = String::new();
        for attempt in 0..=RETRY_DELAYS_MS.len() {
            if attempt > 0 {
                std::thread::sleep(Duration::from_millis(RETRY_DELAYS_MS[attempt - 1]));
            }
            let sent = match (request.method, &text) {
                (PlatformMethod::Post, Some(text)) => self
                    .agent
                    .post(&url)
                    .header("Authorization", &authorization)
                    .content_type("application/json")
                    .send(text),
                _ => self
                    .agent
                    .get(&url)
                    .header("Authorization", &authorization)
                    .call(),
            };
            match sent {
                Ok(mut response) => {
                    let status = response.status().as_u16();
                    let answer = response.body_mut().read_to_string().unwrap_or_default();
                    if (200..300).contains(&status) {
                        return Ok(answer);
                    }
                    if !status_is_retryable(status) {
                        return Err(error_of(status, &answer));
                    }
                    last = format!("HTTP {status}: {}", first_chars(&answer));
                }
                Err(error) => last = error.to_string(),
            }
            warn!("platform: {url} failed ({last}); sending it again with the same key");
        }
        Err(PlatformError {
            code: ERROR_UNREACHABLE.to_string(),
            message: format!(
                "{url} gave no answer after {} attempts: {last}",
                RETRY_DELAYS_MS.len() + 1
            ),
        })
    }
}

/// Work for the worker thread.
enum Job {
    Call(PlatformCall),
    Verify {
        connection_id: u32,
        token: String,
        idempotency_key: String,
    },
}

/// What the worker thread hands back.
#[derive(Default)]
struct Shared {
    replies: Vec<PlatformReply>,
    /// Verify answers by connection id.
    verified: HashMap<u32, NetIdentityDecision>,
}

/// Starts the worker thread; returns where to send jobs.
fn start_worker(config: PlatformConfig, shared: Arc<Mutex<Shared>>) -> Sender<Job> {
    let (jobs, receiver) = channel::<Job>();
    std::thread::Builder::new()
        .name("retreat-platform".to_string())
        .spawn(move || {
            let client = PlatformClient::new(config);
            for job in receiver {
                match job {
                    Job::Call(call) => {
                        let outcome = client.send(&request_of(&call));
                        shared
                            .lock()
                            .expect("platform shared")
                            .replies
                            .push(PlatformReply { call, outcome });
                    }
                    Job::Verify {
                        connection_id,
                        token,
                        idempotency_key,
                    } => {
                        let body = json!({ "token": token, "idempotency_key": idempotency_key });
                        let decision =
                            decision_of_verify(client.post("/api/v1/game/verify-token", &body));
                        shared
                            .lock()
                            .expect("platform shared")
                            .verified
                            .insert(connection_id, decision);
                    }
                }
            }
        })
        .expect("cannot start the platform worker thread");
    jobs
}

/// The HTTP backend of `PlatformLink`.
struct HttpPlatform {
    jobs: Mutex<Sender<Job>>,
    shared: Arc<Mutex<Shared>>,
}

impl PlatformBackend for HttpPlatform {
    fn submit(&self, call: PlatformCall) {
        let _ = self.jobs.lock().expect("jobs").send(Job::Call(call));
    }

    fn take_replies(&self) -> Vec<PlatformReply> {
        std::mem::take(&mut self.shared.lock().expect("platform shared").replies)
    }

    fn is_linked(&self) -> bool {
        true
    }
}

/// The server's identity check against the platform (see the module docs).
pub(crate) struct PlatformIdentityCheck {
    jobs: Mutex<Sender<Job>>,
    shared: Arc<Mutex<Shared>>,
    /// Connections whose verify was started.
    started: Mutex<std::collections::HashSet<u32>>,
    run_id: String,
}

impl NetIdentityCheck for PlatformIdentityCheck {
    fn check(&self, request: NetIdentityRequest) -> NetIdentityDecision {
        let id = request.connection_id;
        if let Some(decision) = self
            .shared
            .lock()
            .expect("platform shared")
            .verified
            .remove(&id)
        {
            self.started.lock().expect("started").remove(&id);
            return decision;
        }
        let Some(token) = request.token else {
            return NetIdentityDecision::Deny {
                reason: "no play token in the hello (open the game with Play on the website)"
                    .to_string(),
            };
        };
        if self.started.lock().expect("started").insert(id) {
            let _ = self.jobs.lock().expect("jobs").send(Job::Verify {
                connection_id: id,
                token: token.to_string(),
                idempotency_key: format!("{}/connection-{id}", self.run_id),
            });
        }
        NetIdentityDecision::Pending
    }
}

/// A run id that differs on every start (time and process id).
fn new_run_id() -> String {
    let nanos = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|elapsed| elapsed.as_nanos())
        .unwrap_or_default();
    format!("run-{:x}-{:x}", nanos, std::process::id())
}

/// Links a server `app` to the platform when the environment says where it is: inserts the HTTP
/// `PlatformLink` and the platform identity check (replacing a game's own check). Prints one line.
pub(crate) fn install_platform_from_env(app: &mut App) -> Result<(), String> {
    let config = platform_config_from(
        std::env::var(PLATFORM_URL_VARIABLE).ok(),
        std::env::var(PLATFORM_KEY_VARIABLE).ok(),
    )?;
    if let Some(config) = config {
        install_platform(app, config);
    }
    Ok(())
}

/// Links `app` to the platform at `config` (see [`install_platform_from_env`]).
pub(crate) fn install_platform(app: &mut App, config: PlatformConfig) {
    println!(
        "retreat-platform: linked to {} (server key from {PLATFORM_KEY_VARIABLE})",
        config.base_url
    );
    let run_id = new_run_id();
    let shared = Arc::new(Mutex::new(Shared::default()));
    let jobs = start_worker(config, shared.clone());
    app.insert_resource(PlatformLink::new(
        HttpPlatform {
            jobs: Mutex::new(jobs.clone()),
            shared: shared.clone(),
        },
        run_id.clone(),
    ));
    app.insert_resource(NetIdentity::new(PlatformIdentityCheck {
        jobs: Mutex::new(jobs),
        shared,
        started: Mutex::new(Default::default()),
        run_id,
    }));
}

#[cfg(test)]
mod tests {
    use super::*;
    use retreat_engine_api::{
        PlatformBoard, PlatformBoardOrder, PlatformBoardScope, PlatformItemType,
    };
    use std::io::{BufRead, BufReader, Read, Write};
    use std::net::TcpListener;

    #[test]
    fn no_url_means_no_platform_and_a_url_needs_a_key() {
        assert_eq!(platform_config_from(None, Some("rsk_1".into())), Ok(None));
        assert_eq!(platform_config_from(Some(" ".into()), None), Ok(None));
        let missing = platform_config_from(Some("http://127.0.0.1:8080".into()), None).unwrap_err();
        assert!(missing.contains(PLATFORM_KEY_VARIABLE), "{missing}");
        assert!(platform_config_from(Some("ftp://x".into()), Some("k".into())).is_err());
        assert_eq!(
            platform_config_from(Some("http://h:1/".into()), Some(" rsk_2 ".into())),
            Ok(Some(PlatformConfig {
                base_url: "http://h:1".into(),
                server_key: "rsk_2".into()
            }))
        );
    }

    #[test]
    fn calls_become_the_website_requests() {
        let post = |path: &str, body: Value| PlatformRequest::post(path, body);
        assert_eq!(
            request_of(&PlatformCall::GrantItem {
                player_id: "p_1".into(),
                type_key: "token".into(),
                idempotency_key: "run/match-1/p_1".into(),
                attributes: None,
            }),
            post(
                "/api/v1/game/items/grant",
                json!({"player_id": "p_1", "type_key": "token", "idempotency_key": "run/match-1/p_1"})
            )
        );
        assert_eq!(
            request_of(&PlatformCall::GrantItem {
                player_id: "p_1".into(),
                type_key: "token".into(),
                idempotency_key: "k".into(),
                attributes: Some(r#"{"level":3}"#.into()),
            })
            .body,
            Some(
                json!({"player_id": "p_1", "type_key": "token", "idempotency_key": "k", "attributes": {"level": 3}})
            )
        );
        assert_eq!(
            request_of(&PlatformCall::DeclareItemTypes {
                schema_version: 2,
                types: vec![PlatformItemType {
                    type_key: "token".into(),
                    name: "Token".into(),
                    tradable: true,
                }],
            }),
            post(
                "/api/v1/game/item-types",
                json!({"schema_version": 2, "types": [{"type_key": "token", "name": "Token", "tradable": true}]})
            )
        );
        assert_eq!(
            request_of(&PlatformCall::ConsumeItem {
                player_id: "p_1".into(),
                item_id: 7,
                idempotency_key: "k".into(),
            }),
            post(
                "/api/v1/game/items/consume",
                json!({"player_id": "p_1", "item_id": 7, "idempotency_key": "k"})
            )
        );
        assert_eq!(
            request_of(&PlatformCall::ListItems {
                player_id: "p_1 &x".into()
            }),
            PlatformRequest {
                method: PlatformMethod::Get,
                path: "/api/v1/game/items?player=p_1%20%26x".into(),
                body: None,
            }
        );
        assert_eq!(
            request_of(&PlatformCall::DeclareBoards {
                schema_version: 1,
                boards: vec![PlatformBoard {
                    board_key: "wins".into(),
                    name: "Wins".into(),
                    order: PlatformBoardOrder::HigherIsBetter,
                    scope: PlatformBoardScope::Weekly,
                    min_value: 0,
                    max_value: 1000,
                }],
            }),
            post(
                "/api/v1/game/boards",
                json!({"schema_version": 1, "boards": [{"board_key": "wins", "name": "Wins",
                    "order": "higher_is_better", "scope": "weekly", "min_value": 0, "max_value": 1000}]})
            )
        );
        assert_eq!(
            request_of(&PlatformCall::ReportScore {
                player_id: "p_1".into(),
                board_key: "wins".into(),
                value: 4,
                idempotency_key: "k".into(),
            }),
            post(
                "/api/v1/game/scores",
                json!({"player_id": "p_1", "board_key": "wins", "value": 4, "idempotency_key": "k"})
            )
        );
    }

    #[test]
    fn verify_answers_become_identity_decisions() {
        assert_eq!(
            decision_of_verify(Ok(r#"{"result":"allow","player_id":"p_ab"}"#.into())),
            NetIdentityDecision::Allow {
                player_id: "p_ab".into()
            }
        );
        let used = decision_of_verify(Err(error_of(
            409,
            r#"{"result":"deny","error":{"code":"token_used","message":"used"}}"#,
        )));
        assert!(
            matches!(&used, NetIdentityDecision::Deny { reason } if reason.starts_with("token_used")),
            "{used:?}"
        );
        let expired = decision_of_verify(Err(error_of(
            410,
            r#"{"error":{"code":"token_expired","message":"old"}}"#,
        )));
        assert!(
            matches!(&expired, NetIdentityDecision::Deny { reason } if reason.starts_with("token_expired"))
        );
        let revoked = decision_of_verify(Err(error_of(
            401,
            r#"{"error":{"code":"server_key_revoked","message":"revoked"}}"#,
        )));
        assert!(
            matches!(&revoked, NetIdentityDecision::Deny { reason } if reason.contains("server_key_create")),
            "a refused key says how to fix it: {revoked:?}"
        );
        assert!(matches!(
            decision_of_verify(Ok("{}".into())),
            NetIdentityDecision::Deny { .. }
        ));
        assert_eq!(error_of(404, "nope").code, "http_404");
        assert!(status_is_retryable(503) && status_is_retryable(429));
        assert!(!status_is_retryable(409));
    }

    /// What the fake website saw: `(request line, authorization, body)` per request.
    type SeenRequests = Arc<Mutex<Vec<(String, String, String)>>>;

    /// A one-thread fake website: answers each request with the next canned `(status, body)` and
    /// records `(request line, authorization, body)`.
    fn fake_website(answers: Vec<(u16, &'static str)>) -> (String, SeenRequests) {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let url = format!("http://{}", listener.local_addr().unwrap());
        let seen = Arc::new(Mutex::new(Vec::new()));
        let record = seen.clone();
        std::thread::spawn(move || {
            for (status, answer) in answers {
                let (stream, _) = listener.accept().unwrap();
                let mut reader = BufReader::new(stream);
                let mut line = String::new();
                reader.read_line(&mut line).unwrap();
                let (mut length, mut auth) = (0usize, String::new());
                loop {
                    let mut header = String::new();
                    reader.read_line(&mut header).unwrap();
                    if header.trim().is_empty() {
                        break;
                    }
                    let lower = header.to_ascii_lowercase();
                    if let Some(value) = lower.strip_prefix("content-length:") {
                        length = value.trim().parse().unwrap();
                    }
                    if lower.starts_with("authorization:") {
                        auth = header["authorization:".len()..].trim().to_string();
                    }
                }
                let mut body = vec![0; length];
                reader.read_exact(&mut body).unwrap();
                record.lock().unwrap().push((
                    line.trim().to_string(),
                    auth,
                    String::from_utf8(body).unwrap(),
                ));
                let mut stream = reader.into_inner();
                write!(
                    stream,
                    "HTTP/1.1 {status} X\r\ncontent-type: application/json\r\ncontent-length: {}\r\nconnection: close\r\n\r\n{answer}",
                    answer.len()
                )
                .unwrap();
            }
        });
        (url, seen)
    }

    fn wait_for<T>(mut ready: impl FnMut() -> Option<T>) -> T {
        for _ in 0..400 {
            if let Some(value) = ready() {
                return value;
            }
            std::thread::sleep(Duration::from_millis(25));
        }
        panic!("no answer within 10 s");
    }

    fn linked_app(url: String) -> App {
        let mut app = App::new();
        install_platform(
            &mut app,
            PlatformConfig {
                base_url: url,
                server_key: "rsk_test".into(),
            },
        );
        app
    }

    #[test]
    fn a_grant_is_sent_with_the_key_and_resent_with_the_same_idempotency_key_after_a_503() {
        let (url, seen) = fake_website(vec![
            (503, "busy"),
            (200, r#"{"item":{"item_id":"i1"},"replayed":false}"#),
        ]);
        let app = linked_app(url);
        let link = app.world().resource::<PlatformLink>();
        assert!(link.is_linked());
        link.submit(PlatformCall::GrantItem {
            player_id: "p_1".into(),
            type_key: "token".into(),
            idempotency_key: "k1".into(),
            attributes: None,
        });
        let replies = wait_for(|| Some(link.take_replies()).filter(|r| !r.is_empty()));
        assert!(
            replies[0].outcome.as_ref().unwrap().contains("i1"),
            "{replies:?}"
        );
        let seen = seen.lock().unwrap();
        assert_eq!(seen.len(), 2, "sent again after the 503");
        for (line, auth, body) in seen.iter() {
            assert!(line.starts_with("POST /api/v1/game/items/grant"), "{line}");
            assert_eq!(auth, "Bearer rsk_test");
            assert!(body.contains(r#""idempotency_key":"k1""#), "{body}");
        }
    }

    #[test]
    fn listing_a_players_items_is_a_get_with_the_key_and_answers_the_platform_json() {
        let (url, seen) = fake_website(vec![(200, r#"{"items":[]}"#)]);
        let app = linked_app(url);
        let link = app.world().resource::<PlatformLink>();
        link.submit(PlatformCall::ListItems {
            player_id: "p_1".into(),
        });
        let replies = wait_for(|| Some(link.take_replies()).filter(|r| !r.is_empty()));
        assert_eq!(replies[0].outcome, Ok(r#"{"items":[]}"#.to_string()));
        let seen = seen.lock().unwrap();
        assert!(
            seen[0].0.starts_with("GET /api/v1/game/items?player=p_1 "),
            "{seen:?}"
        );
        assert_eq!(seen[0].1, "Bearer rsk_test");
        assert!(seen[0].2.is_empty(), "a GET has no body");
    }

    #[test]
    fn the_identity_check_is_pending_until_the_platform_answers_then_allows_its_player_id() {
        let (url, seen) = fake_website(vec![(200, r#"{"result":"allow","player_id":"p_77"}"#)]);
        let app = linked_app(url);
        let identity = app.world().resource::<NetIdentity>();
        let request = NetIdentityRequest {
            connection_id: 4,
            token: Some("rpt1.token"),
        };
        assert_eq!(identity.0.check(request), NetIdentityDecision::Pending);
        let decision = wait_for(|| match identity.0.check(request) {
            NetIdentityDecision::Pending => None,
            decided => Some(decided),
        });
        assert_eq!(
            decision,
            NetIdentityDecision::Allow {
                player_id: "p_77".into()
            }
        );
        let seen = seen.lock().unwrap();
        assert_eq!(
            seen.len(),
            1,
            "one verify per connection, however many hellos"
        );
        assert!(seen[0].0.starts_with("POST /api/v1/game/verify-token"));
        assert!(seen[0].2.contains("rpt1.token") && seen[0].2.contains("/connection-4"));
        let none = identity.0.check(NetIdentityRequest {
            connection_id: 5,
            token: None,
        });
        assert!(matches!(none, NetIdentityDecision::Deny { .. }));
    }

    #[test]
    fn a_refused_token_is_denied_with_the_platform_code() {
        let (url, _seen) = fake_website(vec![(
            409,
            r#"{"result":"deny","error":{"code":"token_used","message":"this play token was already used"}}"#,
        )]);
        let app = linked_app(url);
        let identity = app.world().resource::<NetIdentity>();
        let request = NetIdentityRequest {
            connection_id: 1,
            token: Some("rpt1.used"),
        };
        let decision = wait_for(|| match identity.0.check(request) {
            NetIdentityDecision::Pending => None,
            decided => Some(decided),
        });
        assert!(
            matches!(&decision, NetIdentityDecision::Deny { reason } if reason.starts_with("token_used")),
            "{decision:?}"
        );
    }
}
