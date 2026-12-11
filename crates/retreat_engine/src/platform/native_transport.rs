//! Native WebTransport: a server and a client that implement the `net::transport` traits over
//! `wtransport` (QUIC datagrams). Native only; the browser has its own client in `wasm_transport.rs`.
//!
//! Each object owns a small Tokio runtime on background threads and talks to the game loop through a
//! channel, so `poll` and `send` never block (the traits' contract). Datagrams are unreliable and
//! unordered, which suits input and state messages; the largest message is limited by the connection's
//! datagram size (about 1200 bytes): an oversized message is dropped and counted in
//! `oversized_dropped`.
//!
//! **Testing without a real certificate.** The server makes a self-signed certificate valid for 14 days
//! and publishes its SHA-256 hash ([`WebTransportServer::certificate_hash_hex`]). A client that is given
//! the hash accepts exactly that certificate (the W3C `serverCertificateHashes` mechanism, which
//! browsers support too), so no certificate authority is needed. A production server would use a real
//! certificate and clients would pass no hash.
//!
//! With `--serve-web` the same server also hands the browser build to LAN players
//! (`native_web_server.rs`), using the same certificate.

use std::collections::HashMap;
use std::net::IpAddr;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::sync::{Arc, Mutex};

use wtransport::tls::{Sha256Digest, Sha256DigestFmt};
use wtransport::{ClientConfig, Connection, Endpoint, Identity, ServerConfig};

use bevy::prelude::App;

use super::native_web_server::{
    WebFileServer, detect_lan_address, server_offer_json, startup_lines,
};
use crate::net::client::{ClientConfig as NetClientConfig, install_client};
use crate::net::server::{ServerConfig as NetServerConfig, install_server};
use crate::net::transport::{
    ClientEvent, ClientTransport, ConnectionId, DeferredClientTransport, ServerEvent,
    ServerTransport,
};
use crate::{LaunchOptions, NetLaunch, WebServeLaunch};
use retreat_engine_api::NetAllowedCommands;

/// Ticks between state broadcasts of a server started with `--server`.
const SERVER_STATE_INTERVAL_TICKS: u64 = 2;
/// Safety margin (ticks) a client started with `--connect` adds to the measured round trip.
const CLIENT_MARGIN_TICKS: i64 = 6;

/// Turns `--server` / `--connect` into the networking systems of `app`. Call it after the game's
/// plugins (the server's allow-list is the game's `NetAllowedCommands` resource). A server prints one
/// line, `retreat-net: listening on UDP port <port> certificate-hash <hex>`, so a script that starts
/// clients can read the port and the certificate hash from its output.
pub(crate) fn install_net(app: &mut App, options: &LaunchOptions) -> Result<(), String> {
    match &options.net {
        NetLaunch::Off => Ok(()),
        NetLaunch::Server { port } => {
            let lan = options
                .web
                .as_ref()
                .and_then(|web| web.lan_address.or_else(detect_lan_address));
            let identity = self_signed_identity(lan)?;
            let web_identity = identity.clone_identity();
            let transport = WebTransportServer::start_with_identity(*port, identity)?;
            println!(
                "retreat-net: listening on UDP port {} certificate-hash {}",
                transport.port,
                transport.certificate_hash_hex()
            );
            if let Some(web) = &options.web {
                serve_web(web, lan, &web_identity, &transport)?;
            }
            if let Some(path) = &options.server_offer_file {
                let offer = server_offer_json(transport.port, transport.certificate_hash_hex());
                std::fs::write(path, offer).map_err(|error| {
                    format!(
                        "cannot write the server offer to {}: {error}",
                        path.display()
                    )
                })?;
                println!("retreat-net: server offer written to {}", path.display());
            }
            // A server linked to the platform (RETREAT_PLATFORM_URL) verifies play tokens there.
            super::native_platform::install_platform_from_env(app)?;
            let allowed = app
                .world()
                .get_resource::<NetAllowedCommands>()
                .map(|allowed| allowed.0.iter().cloned().collect())
                .unwrap_or_default();
            install_server(
                app,
                NetServerConfig {
                    allowed_commands: allowed,
                    state_interval_ticks: SERVER_STATE_INTERVAL_TICKS,
                    limits: Default::default(),
                    send_budget_bytes: crate::net::state_delta::DEFAULT_SEND_BUDGET_BYTES,
                },
                transport,
            );
            Ok(())
        }
        NetLaunch::Client { url, cert_hash } => {
            // A wrong hash is reported at launch; the connection itself starts when the client
            // may say hello (a game with a login screen waits for the name).
            if let Some(hash) = cert_hash {
                parse_certificate_hash(hash)?;
            }
            let (url, cert_hash) = (url.clone(), cert_hash.clone());
            let transport = DeferredClientTransport::new(Box::new(move || {
                WebTransportClient::connect(&url, cert_hash.as_deref())
                    .map(|transport| Box::new(transport) as Box<dyn ClientTransport>)
            }));
            install_client(
                app,
                NetClientConfig {
                    margin_ticks: CLIENT_MARGIN_TICKS,
                    nonce: std::process::id(),
                    token: options.identity_token.clone(),
                },
                transport,
            );
            Ok(())
        }
    }
}

/// The server's certificate: for this computer's names and, when it serves the local network, its
/// address there.
fn self_signed_identity(lan: Option<IpAddr>) -> Result<Identity, String> {
    let mut names = vec![
        "localhost".to_string(),
        "127.0.0.1".to_string(),
        "::1".to_string(),
    ];
    names.extend(lan.map(|address| address.to_string()));
    Identity::self_signed(names)
        .map_err(|error| format!("cannot make a self-signed certificate: {error}"))
}

/// Starts the HTTPS page server and prints what to open.
fn serve_web(
    web: &WebServeLaunch,
    lan: Option<IpAddr>,
    identity: &Identity,
    transport: &WebTransportServer,
) -> Result<(), String> {
    let server = WebFileServer::start(
        &web.directory,
        web.port,
        identity.certificate_chain().as_slice()[0].der().to_vec(),
        identity.private_key().secret_der().to_vec(),
        server_offer_json(transport.port, transport.certificate_hash_hex()),
    )?;
    for line in startup_lines(lan, server.port, transport.port) {
        println!("{line}");
    }
    Ok(())
}

fn runtime() -> Result<tokio::runtime::Runtime, String> {
    tokio::runtime::Builder::new_multi_thread()
        .worker_threads(2)
        .enable_all()
        .build()
        .map_err(|error| format!("cannot start the network runtime: {error}"))
}

/// Parses a certificate hash written as 64 hex digits, with or without `:` separators.
pub fn parse_certificate_hash(text: &str) -> Result<Sha256Digest, String> {
    let digits: String = text.chars().filter(|c| *c != ':').collect();
    if digits.len() != 64 || !digits.chars().all(|c| c.is_ascii_hexdigit()) {
        return Err(format!(
            "certificate hash `{text}` must be 64 hexadecimal digits (a SHA-256), optionally separated by `:`"
        ));
    }
    let mut bytes = [0u8; 32];
    for (index, byte) in bytes.iter_mut().enumerate() {
        *byte = u8::from_str_radix(&digits[index * 2..index * 2 + 2], 16)
            .map_err(|error| error.to_string())?;
    }
    Ok(Sha256Digest::new(bytes))
}

type Connections = Arc<Mutex<HashMap<ConnectionId, Connection>>>;

/// A WebTransport server.
pub struct WebTransportServer {
    events: Receiver<ServerEvent>,
    connections: Connections,
    /// SHA-256 of the self-signed certificate, to give to clients (hex with `:`).
    certificate_hash: String,
    pub port: u16,
    /// Messages that were too large for a datagram and were dropped.
    pub oversized_dropped: Arc<AtomicU64>,
    // Keeps the runtime (and so the accept loop) alive.
    _runtime: tokio::runtime::Runtime,
}

impl WebTransportServer {
    /// Starts listening on `port` (0 picks a free port; see `self.port`).
    pub fn start(port: u16) -> Result<Self, String> {
        Self::start_with_identity(port, self_signed_identity(None)?)
    }

    fn start_with_identity(port: u16, identity: Identity) -> Result<Self, String> {
        let runtime = runtime()?;
        let certificate_hash = identity.certificate_chain().as_slice()[0]
            .hash()
            .fmt(Sha256DigestFmt::DottedHex)
            .replace(':', "");
        let config = ServerConfig::builder()
            .with_bind_default(port)
            .with_identity(identity)
            .build();
        let endpoint = {
            let _guard = runtime.enter();
            Endpoint::server(config)
                .map_err(|error| format!("cannot listen on UDP port {port}: {error}"))?
        };
        let bound_port = endpoint
            .local_addr()
            .map_err(|error| error.to_string())?
            .port();
        let (sender, events) = channel();
        let connections: Connections = Arc::default();
        runtime.spawn(accept_loop(endpoint, sender, connections.clone()));
        Ok(Self {
            events,
            connections,
            certificate_hash,
            port: bound_port,
            oversized_dropped: Arc::new(AtomicU64::new(0)),
            _runtime: runtime,
        })
    }

    /// The certificate hash as 64 hex digits, for clients (`--cert-hash`).
    pub fn certificate_hash_hex(&self) -> &str {
        &self.certificate_hash
    }
}

async fn accept_loop(
    endpoint: Endpoint<wtransport::endpoint::endpoint_side::Server>,
    events: Sender<ServerEvent>,
    connections: Connections,
) {
    let mut next_id: ConnectionId = 0;
    loop {
        let incoming = endpoint.accept().await;
        let events = events.clone();
        let connections = connections.clone();
        let id = next_id;
        next_id += 1;
        tokio::spawn(async move {
            let Ok(request) = incoming.await else { return };
            let Ok(connection) = request.accept().await else {
                return;
            };
            connections.lock().unwrap().insert(id, connection.clone());
            let _ = events.send(ServerEvent::Connected(id));
            while let Ok(datagram) = connection.receive_datagram().await {
                let _ = events.send(ServerEvent::Packet {
                    from: id,
                    bytes: datagram.payload().to_vec(),
                });
            }
            connections.lock().unwrap().remove(&id);
            let _ = events.send(ServerEvent::Disconnected(id));
        });
    }
}

impl ServerTransport for WebTransportServer {
    fn poll(&mut self) -> Vec<ServerEvent> {
        self.events.try_iter().collect()
    }

    fn send(&mut self, to: ConnectionId, bytes: Vec<u8>) {
        let connection = self.connections.lock().unwrap().get(&to).cloned();
        let Some(connection) = connection else {
            return;
        };
        if connection
            .max_datagram_size()
            .is_some_and(|max| bytes.len() > max)
        {
            self.oversized_dropped.fetch_add(1, Ordering::Relaxed);
            return;
        }
        let _ = connection.send_datagram(bytes);
    }

    fn disconnect(&mut self, id: ConnectionId) {
        let connection = self.connections.lock().unwrap().get(&id).cloned();
        if let Some(connection) = connection {
            // The receive loop of this connection then ends and reports `Disconnected`.
            connection.close(wtransport::VarInt::from_u32(1), b"refused by the server");
        }
    }
}

/// A WebTransport client.
pub struct WebTransportClient {
    events: Receiver<ClientEvent>,
    connection: Arc<Mutex<Option<Connection>>>,
    /// Gets a message (or hangs up) once the endpoint has sent everything after the connection ended.
    idle: Receiver<()>,
    pub oversized_dropped: Arc<AtomicU64>,
    _runtime: tokio::runtime::Runtime,
}

impl WebTransportClient {
    /// Connects to `url` (`https://host:port`). With `certificate_hash` the client accepts exactly that
    /// self-signed certificate; with `None` it uses the system's certificate authorities.
    pub fn connect(url: &str, certificate_hash: Option<&str>) -> Result<Self, String> {
        let runtime = runtime()?;
        let builder = ClientConfig::builder().with_bind_default();
        let config = match certificate_hash {
            Some(hash) => builder
                .with_server_certificate_hashes([parse_certificate_hash(hash)?])
                .build(),
            None => builder.with_native_certs().build(),
        };
        let endpoint = {
            let _guard = runtime.enter();
            Endpoint::client(config)
                .map_err(|error| format!("cannot open a client socket: {error}"))?
        };
        let (sender, events) = channel();
        let (idle_sender, idle) = channel();
        let connection: Arc<Mutex<Option<Connection>>> = Arc::default();
        let url = url.to_string();
        let shared = connection.clone();
        runtime.spawn(async move {
            let connected = match endpoint.connect(&url).await {
                Ok(connected) => connected,
                Err(error) => {
                    let _ = sender.send(ClientEvent::Disconnected(format!(
                        "cannot connect to {url}: {error}"
                    )));
                    return;
                }
            };
            *shared.lock().unwrap() = Some(connected.clone());
            let _ = sender.send(ClientEvent::Connected);
            loop {
                match connected.receive_datagram().await {
                    Ok(datagram) => {
                        let _ = sender.send(ClientEvent::Packet(datagram.payload().to_vec()));
                    }
                    Err(error) => {
                        let _ = sender.send(ClientEvent::Disconnected(error.to_string()));
                        break;
                    }
                }
            }
            *shared.lock().unwrap() = None;
            // A closed connection's close frame goes out from the endpoint: wait for it, so a
            // process that exits right after `close` still tells the server.
            endpoint.wait_idle().await;
            let _ = idle_sender.send(());
        });
        Ok(Self {
            events,
            connection,
            idle,
            oversized_dropped: Arc::new(AtomicU64::new(0)),
            _runtime: runtime,
        })
    }
}

impl ClientTransport for WebTransportClient {
    fn poll(&mut self) -> Vec<ClientEvent> {
        self.events.try_iter().collect()
    }

    fn send(&mut self, bytes: Vec<u8>) {
        let connection = self.connection.lock().unwrap().clone();
        let Some(connection) = connection else {
            return;
        };
        if connection
            .max_datagram_size()
            .is_some_and(|max| bytes.len() > max)
        {
            self.oversized_dropped.fetch_add(1, Ordering::Relaxed);
            return;
        }
        let _ = connection.send_datagram(bytes);
    }

    fn close(&mut self) {
        let connection = self.connection.lock().unwrap().take();
        let Some(connection) = connection else {
            return;
        };
        connection.close(wtransport::VarInt::from_u32(0), b"the client quit");
        let _ = self.idle.recv_timeout(CLIENT_CLOSE_WAIT);
    }
}

/// Longest `close` waits for the close to be sent (localhost takes milliseconds).
const CLIENT_CLOSE_WAIT: std::time::Duration = std::time::Duration::from_secs(1);

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{Duration, Instant};

    /// Polls `check` until it returns `Some`, or panics after five seconds.
    fn wait_for<T>(what: &str, mut check: impl FnMut() -> Option<T>) -> T {
        let deadline = Instant::now() + Duration::from_secs(5);
        while Instant::now() < deadline {
            if let Some(found) = check() {
                return found;
            }
            std::thread::sleep(Duration::from_millis(5));
        }
        panic!("timed out waiting for {what}");
    }

    #[test]
    fn certificate_hashes_parse_with_or_without_colons_and_reject_garbage() {
        let plain = "ab".repeat(32);
        let colons = vec!["ab"; 32].join(":");
        assert_eq!(
            parse_certificate_hash(&plain),
            parse_certificate_hash(&colons)
        );
        assert!(parse_certificate_hash(&plain).is_ok());
        assert!(
            parse_certificate_hash("12345")
                .unwrap_err()
                .contains("64 hexadecimal digits")
        );
        assert!(parse_certificate_hash(&"zz".repeat(32)).is_err());
    }

    #[test]
    fn a_client_with_the_certificate_hash_exchanges_datagrams_with_the_server() {
        let mut server = WebTransportServer::start(0).expect("server");
        let url = format!("https://127.0.0.1:{}", server.port);
        let mut client =
            WebTransportClient::connect(&url, Some(server.certificate_hash_hex())).expect("client");

        let connection_id = wait_for("the server to see the client", || {
            server.poll().into_iter().find_map(|event| match event {
                ServerEvent::Connected(id) => Some(id),
                _ => None,
            })
        });
        wait_for("the client to connect", || {
            client
                .poll()
                .into_iter()
                .any(|event| event == ClientEvent::Connected)
                .then_some(())
        });

        client.send(b"hello server".to_vec());
        let received = wait_for("a datagram at the server", || {
            server.poll().into_iter().find_map(|event| match event {
                ServerEvent::Packet { from, bytes } => Some((from, bytes)),
                _ => None,
            })
        });
        assert_eq!(received, (connection_id, b"hello server".to_vec()));

        server.send(connection_id, b"hello client".to_vec());
        let reply = wait_for("a datagram at the client", || {
            client.poll().into_iter().find_map(|event| match event {
                ClientEvent::Packet(bytes) => Some(bytes),
                _ => None,
            })
        });
        assert_eq!(reply, b"hello client".to_vec());
    }

    #[test]
    fn a_client_that_closes_is_seen_leaving_at_once_and_dropping_it_after_is_fine() {
        // Before 2026-12-10 a quitting client sent nothing and the server noticed only after the
        // 30 s idle timeout; `wait_for` gives up after 5 s.
        let mut server = WebTransportServer::start(0).expect("server");
        let url = format!("https://127.0.0.1:{}", server.port);
        let mut client =
            WebTransportClient::connect(&url, Some(server.certificate_hash_hex())).expect("client");
        let connection_id = wait_for("the server to see the client", || {
            server.poll().into_iter().find_map(|event| match event {
                ServerEvent::Connected(id) => Some(id),
                _ => None,
            })
        });
        wait_for("the client to connect", || {
            client
                .poll()
                .into_iter()
                .any(|event| event == ClientEvent::Connected)
                .then_some(())
        });
        client.close();
        drop(client);
        let left = wait_for("the server to see the client leave", || {
            server.poll().into_iter().find_map(|event| match event {
                ServerEvent::Disconnected(id) => Some(id),
                _ => None,
            })
        });
        assert_eq!(left, connection_id);
    }

    #[test]
    fn a_client_with_the_wrong_certificate_hash_is_refused() {
        let server = WebTransportServer::start(0).expect("server");
        let url = format!("https://127.0.0.1:{}", server.port);
        let wrong = "00".repeat(32);
        let mut client = WebTransportClient::connect(&url, Some(&wrong)).expect("client object");
        let reason = wait_for("the refusal", || {
            client.poll().into_iter().find_map(|event| match event {
                ClientEvent::Disconnected(reason) => Some(reason),
                _ => None,
            })
        });
        assert!(reason.contains("cannot connect"), "{reason}");
    }

    #[test]
    fn a_datagram_larger_than_the_connection_allows_is_dropped_and_counted() {
        let mut server = WebTransportServer::start(0).expect("server");
        let url = format!("https://127.0.0.1:{}", server.port);
        let mut client =
            WebTransportClient::connect(&url, Some(server.certificate_hash_hex())).expect("client");
        wait_for("the client to connect", || {
            client
                .poll()
                .into_iter()
                .any(|event| event == ClientEvent::Connected)
                .then_some(())
        });
        client.send(vec![0u8; 100_000]);
        assert_eq!(client.oversized_dropped.load(Ordering::Relaxed), 1);
        // The server is untouched.
        assert!(
            server
                .poll()
                .iter()
                .all(|event| !matches!(event, ServerEvent::Packet { .. }))
        );
    }
}
