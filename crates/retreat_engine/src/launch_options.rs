//! Command-line arguments every Retreat app accepts.

use retreat_engine_api::serde_json;

use std::net::IpAddr;
use std::path::PathBuf;
use std::time::Duration;

/// The seed used when `--seed` is not given.
pub const DEFAULT_SEED: u64 = 0;

/// Shown after every launch-argument error.
/// Frames per second of a headless app that runs on real time: twice the 64 Hz tick, so a tick
/// waits at most half a tick for its frame.
const HEADLESS_FRAMES_PER_SECOND: f64 = 128.0;

const LAUNCH_USAGE: &str = "usage: <app> [--commands <script.cmds>] [--seed <whole number>] [--headless [--no-render]] [--software-renderer] [--real-time] [--lean-scene] [--sound] [--records-dir <folder>] [--server <port> [--server-offer-file <file>] [--serve-web <web build directory> [--web-port <port>] [--lan-address <ip>]] | --connect <https://host:port> [--cert-hash <64 hex digits>] [--identity-token <token>] [--bots <count> [--bot-first <number>]]]";

/// Whether and how the app takes part in a network game.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub enum NetLaunch {
    /// Single player.
    #[default]
    Off,
    /// `--server <port>`: the authoritative server, listening on that UDP port (0 picks a free one).
    Server { port: u16 },
    /// `--connect <url>`: a predicting client. `cert_hash` pins a self-signed certificate (as printed
    /// by the server); without it the system's certificate authorities are used.
    Client {
        url: String,
        cert_hash: Option<String>,
    },
}

/// Most bot clients one process runs (`--bots`); more bots run in several processes
/// (`--bot-first`). The server's default `max_connections` is 64.
pub const MAX_BOTS_PER_PROCESS: u32 = 64;

/// `--bots <count> [--bot-first <number>]` (native only, crawler plan CE6): this process runs
/// `count` bot clients of `--connect`, each a real connection running the `--commands` script with
/// `{bot}` replaced by its number (`first`, `first + 1`, ...). See `platform/native_bots.rs`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct BotsLaunch {
    pub count: u32,
    pub first: u32,
}

/// The TCP port of the page served by `--serve-web` unless `--web-port` says otherwise.
pub const DEFAULT_WEB_PORT: u16 = 8443;

/// `--serve-web`: the server also hands the browser build to players on the local network.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct WebServeLaunch {
    /// The web build's output directory (it has `index.html`).
    pub directory: PathBuf,
    /// `--web-port` (0 picks a free one).
    pub port: u16,
    /// `--lan-address`: this computer's address on the local network, when the detected one is wrong.
    pub lan_address: Option<IpAddr>,
}

/// What the page's server says about itself (`retreat-server.json`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ServerOffer {
    pub web_transport_port: u16,
    pub certificate_hash: String,
}

impl ServerOffer {
    /// Reads the file's text: `null` (a page not served by a game server) is `None`.
    pub fn from_json(text: &str) -> Result<Option<Self>, String> {
        let value: serde_json::Value = serde_json::from_str(text)
            .map_err(|error| format!("retreat-server.json is not JSON: {error}"))?;
        if value.is_null() {
            return Ok(None);
        }
        let port = value["web_transport_port"]
            .as_u64()
            .and_then(|port| u16::try_from(port).ok());
        let hash = value["certificate_hash"].as_str();
        match (port, hash) {
            (Some(web_transport_port), Some(hash)) => Ok(Some(Self {
                web_transport_port,
                certificate_hash: hash.to_string(),
            })),
            _ => Err(format!(
                "retreat-server.json needs `web_transport_port` and `certificate_hash`, got {value}"
            )),
        }
    }
}

/// What the app was asked to do at launch.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LaunchOptions {
    /// `--commands <file>`: a command script to run, one line per frame.
    pub commands_file: Option<PathBuf>,
    /// `--seed <n>`: the seed of the `SimulationRng`.
    pub seed: u64,
    /// `--headless`: no window; cameras render to an offscreen image (native only).
    pub headless: bool,
    /// `--no-render` (needs `--headless`): no GPU at all, nothing is drawn and `snapshot` fails. For
    /// processes that only simulate (a server, a network-check client): without the render cost
    /// they tick at the full fixed rate even on a machine without a GPU.
    pub no_render: bool,
    /// `--software-renderer`: use the CPU fallback GPU adapter (WARP on Windows, lavapipe on
    /// Linux), so rendering works on machines without a GPU, such as CI.
    pub software_renderer: bool,
    /// `--real-time`: a command script runs one line per fixed tick of *real* time instead of as fast
    /// as frames come (needed when other machines must keep up, as in network checks).
    pub real_time: bool,
    /// `--lean-scene` / `?lean_scene=1`: the game may leave out decorative art (the engine inserts the
    /// marker resource `LeanScene`; a game's startup reads it). For slow clients such as a
    /// software-rendered browser in a check, where drawing a whole city costs frames of seconds.
    pub lean_scene: bool,
    /// `--sound` / `?sound=1`: play real sound even when a script is loaded or `--headless` is set.
    pub sound: bool,
    /// `--server`, `--connect`, `--cert-hash`.
    pub net: NetLaunch,
    /// `--serve-web`, `--web-port`, `--lan-address` (a server only).
    pub web: Option<WebServeLaunch>,
    /// `--records-dir <folder>`: where a server keeps its records (also under a script).
    pub records_dir: Option<PathBuf>,
    /// `--bots`: bot clients instead of one app (implies `--headless --no-render --real-time`).
    pub bots: Option<BotsLaunch>,
    /// `--identity-token <token>` (a client), or in the browser the page's `#play_token=<token>`
    /// fragment (read and cleared before launch): the token the client's hello carries for the
    /// server's identity check, set before the client connects (website build step 8: a token run
    /// later through `net.identify` raced the first hello).
    pub identity_token: Option<String>,
    /// `--server-offer-file <file>` (a server): writes `retreat-server.json` (port and certificate
    /// hash, the file a served page reads) there at start, so a page served by another host's files
    /// (the website's `/builds/<game>/`) finds this server on the page's own host.
    pub server_offer_file: Option<PathBuf>,
}

impl Default for LaunchOptions {
    fn default() -> Self {
        Self {
            commands_file: None,
            seed: DEFAULT_SEED,
            headless: false,
            no_render: false,
            software_renderer: false,
            real_time: false,
            lean_scene: false,
            sound: false,
            net: NetLaunch::Off,
            web: None,
            records_dir: None,
            bots: None,
            identity_token: None,
            server_offer_file: None,
        }
    }
}

impl LaunchOptions {
    /// How long a headless app waits between frames. Zero for a deterministic script (a command
    /// script without `--real-time`), which runs one tick per frame as fast as the machine can;
    /// otherwise time is real (a server, a real-time script) and a frame per tick is enough, so the
    /// process does not use a whole CPU core.
    pub fn headless_frame_wait(has_script: bool, real_time: bool) -> Duration {
        if has_script && !real_time {
            Duration::ZERO
        } else {
            Duration::from_secs_f64(1.0 / HEADLESS_FRAMES_PER_SECOND)
        }
    }

    /// True when the sound device must stay silent: a command script is loaded or `--headless` is
    /// set (verify runs), unless `--sound` asks for real playback. Interactive play is audible.
    /// Only the output is muted; the logical audio state is unchanged. The one rule for this.
    pub fn sound_muted(&self) -> bool {
        !self.sound && (self.commands_file.is_some() || self.headless)
    }

    /// Where this app keeps its server records (`records.rs`): the `--records-dir` folder when
    /// given; otherwise memory under a command script and without a file system (browser), and
    /// the default folder for interactive native play. The one rule for this; a network client
    /// drops its store whatever this says.
    pub fn record_location(&self, has_file_system: bool) -> crate::records::RecordLocation {
        use crate::records::{DEFAULT_RECORDS_DIRECTORY, RecordLocation};
        match &self.records_dir {
            Some(directory) if has_file_system => RecordLocation::Files(directory.clone()),
            _ if !has_file_system || self.commands_file.is_some() => RecordLocation::Memory,
            _ => RecordLocation::Files(PathBuf::from(DEFAULT_RECORDS_DIRECTORY)),
        }
    }

    /// Reads the process arguments. In the browser there are none, so this gives the defaults.
    pub fn from_env_args() -> Result<Self, String> {
        // The first argument is the program's own path, not an option.
        Self::parse(std::env::args().skip(1))
    }

    /// Parses arguments (without the program path). Pure, so it is tested directly.
    pub fn parse(args: impl IntoIterator<Item = String>) -> Result<Self, String> {
        let mut options = Self::default();
        let mut cert_hash: Option<String> = None;
        let mut web_directory: Option<PathBuf> = None;
        let mut web_port: Option<u16> = None;
        let mut lan_address: Option<IpAddr> = None;
        let mut bot_count: Option<u32> = None;
        let mut bot_first: Option<u32> = None;
        let mut args = args.into_iter();
        while let Some(flag) = args.next() {
            match flag.as_str() {
                "--commands" => {
                    let value = next_value(&mut args, "--commands")?;
                    options.commands_file = Some(PathBuf::from(value));
                }
                "--seed" => {
                    let value = next_value(&mut args, "--seed")?;
                    options.seed = value.parse().map_err(|error| {
                        format!("--seed `{value}` is not a whole number from 0 to {}: {error}; {LAUNCH_USAGE}", u64::MAX)
                    })?;
                }
                "--headless" => options.headless = true,
                "--no-render" => options.no_render = true,
                "--software-renderer" => options.software_renderer = true,
                "--real-time" => options.real_time = true,
                "--lean-scene" => options.lean_scene = true,
                "--sound" => options.sound = true,
                "--records-dir" => {
                    let value = next_value(&mut args, "--records-dir")?;
                    options.records_dir = Some(PathBuf::from(value));
                }
                "--server" => {
                    let value = next_value(&mut args, "--server")?;
                    let port = value.parse().map_err(|error| {
                        format!("--server `{value}` is not a UDP port from 0 to 65535: {error}; {LAUNCH_USAGE}")
                    })?;
                    options.net = NetLaunch::Server { port };
                }
                "--connect" => {
                    let url = next_value(&mut args, "--connect")?;
                    options.net = NetLaunch::Client {
                        url,
                        cert_hash: None,
                    };
                }
                "--cert-hash" => cert_hash = Some(next_value(&mut args, "--cert-hash")?),
                "--identity-token" => {
                    options.identity_token = Some(next_value(&mut args, "--identity-token")?);
                }
                "--server-offer-file" => {
                    let value = next_value(&mut args, "--server-offer-file")?;
                    options.server_offer_file = Some(PathBuf::from(value));
                }
                "--bots" => {
                    let value = next_value(&mut args, "--bots")?;
                    bot_count = Some(value.parse::<u32>().ok().filter(|count| (1..=MAX_BOTS_PER_PROCESS).contains(count)).ok_or_else(|| {
                        format!("--bots `{value}` is not a count from 1 to {MAX_BOTS_PER_PROCESS}; {LAUNCH_USAGE}")
                    })?);
                }
                "--bot-first" => {
                    let value = next_value(&mut args, "--bot-first")?;
                    bot_first = Some(value.parse::<u32>().ok().filter(|first| *first >= 1).ok_or_else(|| {
                        format!("--bot-first `{value}` is not a bot number of 1 or more; {LAUNCH_USAGE}")
                    })?);
                }
                "--serve-web" => {
                    web_directory = Some(PathBuf::from(next_value(&mut args, "--serve-web")?));
                }
                "--web-port" => {
                    let value = next_value(&mut args, "--web-port")?;
                    web_port = Some(value.parse().map_err(|error| {
                        format!("--web-port `{value}` is not a TCP port from 0 to 65535: {error}; {LAUNCH_USAGE}")
                    })?);
                }
                "--lan-address" => {
                    let value = next_value(&mut args, "--lan-address")?;
                    lan_address = Some(value.parse().map_err(|error| {
                        format!(
                            "--lan-address `{value}` is not an IP address: {error}; {LAUNCH_USAGE}"
                        )
                    })?);
                }
                unknown => {
                    return Err(format!(
                        "unknown launch argument `{unknown}`; {LAUNCH_USAGE}"
                    ));
                }
            }
        }
        if options.no_render && !options.headless {
            return Err(format!(
                "--no-render only makes sense with --headless (a window needs the GPU); {LAUNCH_USAGE}"
            ));
        }
        match (&mut options.net, cert_hash) {
            (
                NetLaunch::Client {
                    cert_hash: slot, ..
                },
                Some(hash),
            ) => *slot = Some(hash),
            (_, Some(_)) => {
                return Err(format!(
                    "--cert-hash only makes sense with --connect; {LAUNCH_USAGE}"
                ));
            }
            _ => {}
        }
        if options.identity_token.is_some() && !matches!(options.net, NetLaunch::Client { .. }) {
            return Err(format!(
                "--identity-token only makes sense with --connect; {LAUNCH_USAGE}"
            ));
        }
        if options.server_offer_file.is_some() && !matches!(options.net, NetLaunch::Server { .. }) {
            return Err(format!(
                "--server-offer-file only makes sense with --server; {LAUNCH_USAGE}"
            ));
        }
        match web_directory {
            Some(directory) => {
                if !matches!(options.net, NetLaunch::Server { .. }) {
                    return Err(format!(
                        "--serve-web only makes sense with --server; {LAUNCH_USAGE}"
                    ));
                }
                options.web = Some(WebServeLaunch {
                    directory,
                    port: web_port.unwrap_or(DEFAULT_WEB_PORT),
                    lan_address,
                });
            }
            None if web_port.is_some() || lan_address.is_some() => {
                return Err(format!(
                    "--web-port and --lan-address only make sense with --serve-web; {LAUNCH_USAGE}"
                ));
            }
            None => {}
        }
        match (bot_count, bot_first) {
            (Some(count), first) => {
                if !matches!(options.net, NetLaunch::Client { .. })
                    || options.commands_file.is_none()
                {
                    return Err(format!(
                        "--bots needs --connect (the server the bots join) and --commands (the script every bot runs, `{{bot}}` replaced by its number); {LAUNCH_USAGE}"
                    ));
                }
                // A bot never draws, and its script keeps pace with the other machines.
                options.headless = true;
                options.no_render = true;
                options.real_time = true;
                options.bots = Some(BotsLaunch {
                    count,
                    first: first.unwrap_or(1),
                });
            }
            (None, Some(_)) => {
                return Err(format!(
                    "--bot-first only makes sense with --bots; {LAUNCH_USAGE}"
                ));
            }
            (None, None) => {}
        }
        Ok(options)
    }

    /// A page served by a game server joins that server by itself: unless the URL already said
    /// `connect`, connect to the offered port on the host the page came from (as the browser writes
    /// it, so an IPv6 address has its brackets).
    pub fn join_offered_server(&mut self, page_host: &str, offer: ServerOffer) {
        if self.net == NetLaunch::Off {
            self.net = NetLaunch::Client {
                url: format!("https://{page_host}:{}", offer.web_transport_port),
                cert_hash: Some(offer.certificate_hash),
            };
        }
    }
}

/// Shown after every URL launch-option error (browser builds).
const URL_USAGE: &str = "usage: page URL `?commands=<path to .cmds>&seed=<whole number>&real_time=1&lean_scene=1&sound=1&connect=<https://host:port>&cert_hash=<64 hex digits>` (all optional)";

/// The play token in a page URL's fragment (`#play_token=<token>`, possibly among other `&` parts),
/// percent-decoded; `None` without one or when it is empty. The website's Play page frames a build at
/// `<build_url>#play_token=<token>` (a fragment never reaches a server log or a Referer). A platform
/// feature of every game build: any game launched from the website gets its token this way. Pure.
pub fn play_token_of_fragment(fragment: &str) -> Option<String> {
    fragment
        .trim_start_matches('#')
        .split('&')
        .find_map(|part| part.strip_prefix("play_token="))
        .map(percent_decode)
        .filter(|token| !token.is_empty())
}

/// Decodes `%XX` escapes (a play token is URL-safe; this only guards against an encoded copy).
fn percent_decode(text: &str) -> String {
    let bytes = text.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut index = 0;
    while index < bytes.len() {
        let hex = bytes.get(index + 1..index + 3).and_then(|pair| {
            std::str::from_utf8(pair)
                .ok()
                .and_then(|pair| u8::from_str_radix(pair, 16).ok())
        });
        match (bytes[index], hex) {
            (b'%', Some(value)) => {
                out.push(value);
                index += 3;
            }
            (byte, _) => {
                out.push(byte);
                index += 1;
            }
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}

impl LaunchOptions {
    /// Reads the browser page's URL query, already split into decoded `(key, value)` pairs
    /// (`?commands=scripts/verify/a.cmds&seed=3`). The script path is fetched relative to the
    /// page. `--headless` and `--software-renderer` have no browser meaning and are rejected.
    pub fn from_url_query_pairs(
        pairs: impl IntoIterator<Item = (String, String)>,
    ) -> Result<Self, String> {
        let mut options = Self::default();
        let mut cert_hash: Option<String> = None;
        for (key, value) in pairs {
            match key.as_str() {
                "commands" => options.commands_file = Some(PathBuf::from(value)),
                "real_time" => options.real_time = matches!(value.as_str(), "1" | "true"),
                "lean_scene" => options.lean_scene = matches!(value.as_str(), "1" | "true"),
                "sound" => options.sound = matches!(value.as_str(), "1" | "true"),
                "connect" => {
                    options.net = NetLaunch::Client {
                        url: value,
                        cert_hash: None,
                    };
                }
                "cert_hash" => cert_hash = Some(value),
                "seed" => {
                    options.seed = value.parse().map_err(|error| {
                        format!("seed `{value}` is not a whole number from 0 to {}: {error}; {URL_USAGE}", u64::MAX)
                    })?;
                }
                unknown => {
                    return Err(format!(
                        "unknown URL launch option `{unknown}`; {URL_USAGE}"
                    ));
                }
            }
        }
        match (&mut options.net, cert_hash) {
            (
                NetLaunch::Client {
                    cert_hash: slot, ..
                },
                Some(hash),
            ) => *slot = Some(hash),
            (_, Some(_)) => {
                return Err(format!(
                    "cert_hash only makes sense with connect; {URL_USAGE}"
                ));
            }
            _ => {}
        }
        Ok(options)
    }
}

/// Takes the value that must follow `flag`.
fn next_value(args: &mut impl Iterator<Item = String>, flag: &str) -> Result<String, String> {
    args.next()
        .ok_or_else(|| format!("{flag} needs a value; {LAUNCH_USAGE}"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::records::RecordLocation;

    #[test]
    fn records_are_files_for_play_memory_under_scripts_and_a_named_folder_wins() {
        let play = LaunchOptions::default();
        assert_eq!(
            play.record_location(true),
            RecordLocation::Files(PathBuf::from("records"))
        );
        assert_eq!(play.record_location(false), RecordLocation::Memory);
        let script =
            LaunchOptions::parse(["--commands".to_string(), "a.cmds".to_string()]).unwrap();
        assert_eq!(script.record_location(true), RecordLocation::Memory);
        let named = LaunchOptions::parse(
            ["--commands", "a.cmds", "--records-dir", "target/rec"].map(String::from),
        )
        .unwrap();
        assert_eq!(
            named.record_location(true),
            RecordLocation::Files(PathBuf::from("target/rec"))
        );
        assert_eq!(named.record_location(false), RecordLocation::Memory);
        let error = LaunchOptions::parse(["--records-dir".to_string()]).unwrap_err();
        assert!(error.contains("--records-dir needs a value"), "{error}");
    }

    fn parse(args: &[&str]) -> Result<LaunchOptions, String> {
        LaunchOptions::parse(args.iter().map(|arg| arg.to_string()))
    }

    #[test]
    fn no_arguments_give_the_defaults() {
        assert_eq!(parse(&[]), Ok(LaunchOptions::default()));
    }

    #[test]
    fn reads_commands_file_and_seed_in_any_order() {
        let expected = LaunchOptions {
            commands_file: Some(PathBuf::from("scripts/verify/a.cmds")),
            seed: 42,
            ..LaunchOptions::default()
        };
        assert_eq!(
            parse(&["--commands", "scripts/verify/a.cmds", "--seed", "42"]),
            Ok(expected.clone())
        );
        assert_eq!(
            parse(&["--seed", "42", "--commands", "scripts/verify/a.cmds"]),
            Ok(expected)
        );
    }

    #[test]
    fn no_render_needs_headless() {
        let options = parse(&["--headless", "--no-render"]).expect("valid arguments");
        assert!(options.no_render);
        let error = parse(&["--no-render"]).unwrap_err();
        assert!(
            error.contains("--no-render only makes sense with --headless"),
            "{error}"
        );
    }

    #[test]
    fn reads_headless_and_software_renderer_switches() {
        let options = parse(&["--headless", "--software-renderer"]).expect("valid arguments");
        assert!(options.headless);
        assert!(options.software_renderer);
        assert_eq!(options.commands_file, None);
    }

    #[test]
    fn flag_without_value_is_an_error() {
        let error = parse(&["--commands"]).unwrap_err();
        assert!(error.contains("--commands needs a value"), "{error}");
    }

    #[test]
    fn seed_that_is_not_a_number_is_an_error() {
        let error = parse(&["--seed", "-1"]).unwrap_err();
        assert!(
            error.contains("--seed `-1` is not a whole number"),
            "{error}"
        );
    }

    fn url(pairs: &[(&str, &str)]) -> Result<LaunchOptions, String> {
        LaunchOptions::from_url_query_pairs(
            pairs
                .iter()
                .map(|(key, value)| (key.to_string(), value.to_string())),
        )
    }

    #[test]
    fn the_play_token_comes_from_the_fragment() {
        assert_eq!(
            play_token_of_fragment("#play_token=rpt1.ab.cd"),
            Some("rpt1.ab.cd".to_string())
        );
        assert_eq!(
            play_token_of_fragment("#x=1&play_token=rpt1%2Eab"),
            Some("rpt1.ab".to_string())
        );
        assert_eq!(play_token_of_fragment(""), None);
        assert_eq!(play_token_of_fragment("#play_token="), None);
        assert_eq!(play_token_of_fragment("#other=1"), None);
    }

    #[test]
    fn identity_token_and_offer_file_need_their_side() {
        let client = LaunchOptions::parse(
            [
                "--connect",
                "https://127.0.0.1:5000",
                "--identity-token",
                "t1",
            ]
            .map(String::from),
        )
        .unwrap();
        assert_eq!(client.identity_token, Some("t1".to_string()));
        let server = LaunchOptions::parse(
            ["--server", "0", "--server-offer-file", "o.json"].map(String::from),
        )
        .unwrap();
        assert_eq!(server.server_offer_file, Some(PathBuf::from("o.json")));
        let wrong = LaunchOptions::parse(["--identity-token", "t1"].map(String::from)).unwrap_err();
        assert!(wrong.contains("only makes sense with --connect"), "{wrong}");
        let wrong =
            LaunchOptions::parse(["--server-offer-file", "o.json"].map(String::from)).unwrap_err();
        assert!(wrong.contains("only makes sense with --server"), "{wrong}");
    }

    #[test]
    fn url_query_gives_commands_and_seed() {
        let options =
            url(&[("commands", "scripts/verify/a.cmds"), ("seed", "7")]).expect("valid query");
        assert_eq!(
            options.commands_file,
            Some(PathBuf::from("scripts/verify/a.cmds"))
        );
        assert_eq!(options.seed, 7);
        assert_eq!(url(&[]), Ok(LaunchOptions::default()));
    }

    #[test]
    fn url_query_rejects_unknown_keys_and_bad_seeds() {
        let error = url(&[("headless", "1")]).unwrap_err();
        assert!(
            error.contains("unknown URL launch option `headless`"),
            "{error}"
        );
        let error = url(&[("seed", "x")]).unwrap_err();
        assert!(error.contains("seed `x` is not a whole number"), "{error}");
    }

    #[test]
    fn sound_is_muted_for_scripts_and_headless_unless_asked() {
        assert!(!parse(&[]).unwrap().sound_muted());
        assert!(parse(&["--commands", "a.cmds"]).unwrap().sound_muted());
        assert!(parse(&["--headless"]).unwrap().sound_muted());
        assert!(
            !parse(&["--commands", "a.cmds", "--sound"])
                .unwrap()
                .sound_muted()
        );
        assert!(!parse(&["--headless", "--sound"]).unwrap().sound_muted());
        assert!(parse(&["--sound"]).unwrap().sound);
    }

    #[test]
    fn the_lean_scene_option_comes_from_the_flag_or_the_url() {
        assert!(!LaunchOptions::default().lean_scene);
        let flag = LaunchOptions::parse(["--lean-scene".to_string()]).unwrap();
        assert!(flag.lean_scene);
        assert!(url(&[("lean_scene", "1")]).unwrap().lean_scene);
        assert!(!url(&[("lean_scene", "0")]).unwrap().lean_scene);
    }

    #[test]
    fn url_sound_option_turns_real_playback_on() {
        let muted = url(&[("commands", "a.cmds")]).unwrap();
        assert!(muted.sound_muted());
        let loud = url(&[("commands", "a.cmds"), ("sound", "1")]).unwrap();
        assert!(loud.sound && !loud.sound_muted());
        assert!(!url(&[("sound", "0")]).unwrap().sound);
    }

    #[test]
    fn unknown_argument_is_an_error_with_usage() {
        let error = parse(&["--fast"]).unwrap_err();
        assert!(
            error.contains("unknown launch argument `--fast`"),
            "{error}"
        );
        assert!(error.contains("usage:"), "{error}");
    }

    #[test]
    fn reads_the_network_options() {
        let server = parse(&["--server", "4433", "--real-time"]).unwrap();
        assert_eq!(server.net, NetLaunch::Server { port: 4433 });
        assert!(server.real_time);
        let client = parse(&["--connect", "https://127.0.0.1:4433", "--cert-hash", "ab"]).unwrap();
        assert_eq!(
            client.net,
            NetLaunch::Client {
                url: "https://127.0.0.1:4433".to_string(),
                cert_hash: Some("ab".to_string())
            }
        );
        // The order of --connect and --cert-hash does not matter.
        let reversed = parse(&["--cert-hash", "ab", "--connect", "https://h:1"]).unwrap();
        assert!(matches!(
            reversed.net,
            NetLaunch::Client {
                cert_hash: Some(_),
                ..
            }
        ));
        assert_eq!(parse(&[]).unwrap().net, NetLaunch::Off);
    }

    #[test]
    fn network_option_mistakes_are_explained() {
        let error = parse(&["--cert-hash", "ab"]).unwrap_err();
        assert!(
            error.contains("--cert-hash only makes sense with --connect"),
            "{error}"
        );
        let error = parse(&["--server", "port"]).unwrap_err();
        assert!(error.contains("not a UDP port"), "{error}");
        let error = parse(&["--connect"]).unwrap_err();
        assert!(error.contains("--connect needs a value"), "{error}");
    }

    #[test]
    fn reads_the_network_options_from_the_url() {
        let pairs = [
            ("connect", "https://127.0.0.1:4433"),
            ("cert_hash", "ab"),
            ("real_time", "1"),
        ]
        .map(|(key, value)| (key.to_string(), value.to_string()));
        let options = LaunchOptions::from_url_query_pairs(pairs).unwrap();
        assert!(options.real_time);
        assert_eq!(
            options.net,
            NetLaunch::Client {
                url: "https://127.0.0.1:4433".to_string(),
                cert_hash: Some("ab".to_string())
            }
        );
        let lonely = [("cert_hash".to_string(), "ab".to_string())];
        let error = LaunchOptions::from_url_query_pairs(lonely).unwrap_err();
        assert!(
            error.contains("cert_hash only makes sense with connect"),
            "{error}"
        );
    }

    #[test]
    fn reads_the_web_serving_options() {
        let server = parse(&["--server", "5000", "--serve-web", "target/web"]).unwrap();
        assert_eq!(
            server.web,
            Some(WebServeLaunch {
                directory: PathBuf::from("target/web"),
                port: DEFAULT_WEB_PORT,
                lan_address: None,
            })
        );
        let chosen = parse(&[
            "--serve-web",
            "web",
            "--web-port",
            "0",
            "--lan-address",
            "192.168.1.9",
            "--server",
            "0",
        ])
        .unwrap()
        .web
        .unwrap();
        assert_eq!(chosen.port, 0);
        assert_eq!(chosen.lan_address, Some("192.168.1.9".parse().unwrap()));
        let error = parse(&["--serve-web", "web"]).unwrap_err();
        assert!(error.contains("only makes sense with --server"), "{error}");
        let error = parse(&["--server", "0", "--web-port", "1"]).unwrap_err();
        assert!(
            error.contains("only make sense with --serve-web"),
            "{error}"
        );
        let error = parse(&["--lan-address", "here"]).unwrap_err();
        assert!(error.contains("not an IP address"), "{error}");
    }

    #[test]
    fn a_served_page_joins_its_server_unless_the_url_chose_one() {
        let offer =
            ServerOffer::from_json(r#"{"web_transport_port":5000,"certificate_hash":"ab"}"#)
                .unwrap()
                .unwrap();
        let mut options = url(&[]).unwrap();
        options.join_offered_server("192.168.1.9", offer.clone());
        assert_eq!(
            options.net,
            NetLaunch::Client {
                url: "https://192.168.1.9:5000".to_string(),
                cert_hash: Some("ab".to_string()),
            }
        );
        let mut chosen = url(&[("connect", "https://other:1")]).unwrap();
        let before = chosen.clone();
        chosen.join_offered_server("192.168.1.9", offer);
        assert_eq!(chosen, before);
        assert_eq!(ServerOffer::from_json("null\n"), Ok(None));
        assert!(ServerOffer::from_json("<html>").is_err());
        let error = ServerOffer::from_json(r#"{"web_transport_port":70000}"#).unwrap_err();
        assert!(error.contains("certificate_hash"), "{error}");
    }

    #[test]
    fn only_a_deterministic_script_runs_headless_frames_back_to_back() {
        assert_eq!(
            LaunchOptions::headless_frame_wait(true, false),
            Duration::ZERO
        );
        for (script, real_time) in [(false, false), (false, true), (true, true)] {
            let wait = LaunchOptions::headless_frame_wait(script, real_time);
            assert!(wait > Duration::from_millis(5) && wait < Duration::from_millis(10));
        }
    }

    #[test]
    fn bots_need_a_server_and_a_script_and_never_draw() {
        let options = parse(&[
            "--connect",
            "https://127.0.0.1:9",
            "--commands",
            "bot.cmds",
            "--bots",
            "32",
            "--bot-first",
            "33",
        ])
        .expect("valid arguments");
        assert_eq!(
            options.bots,
            Some(BotsLaunch {
                count: 32,
                first: 33
            })
        );
        assert!(options.headless && options.no_render && options.real_time);
        let one = parse(&[
            "--connect",
            "https://127.0.0.1:9",
            "--commands",
            "b.cmds",
            "--bots",
            "1",
        ])
        .unwrap();
        assert_eq!(one.bots, Some(BotsLaunch { count: 1, first: 1 }));
        let error = parse(&["--commands", "b.cmds", "--bots", "2"]).unwrap_err();
        assert!(error.contains("--bots needs --connect"), "{error}");
        let error = parse(&["--connect", "https://127.0.0.1:9", "--bots", "2"]).unwrap_err();
        assert!(error.contains("--commands"), "{error}");
        let error = parse(&[
            "--connect",
            "https://127.0.0.1:9",
            "--commands",
            "b.cmds",
            "--bots",
            "0",
        ])
        .unwrap_err();
        assert!(error.contains("from 1 to 64"), "{error}");
        let error = parse(&[
            "--connect",
            "https://127.0.0.1:9",
            "--commands",
            "b.cmds",
            "--bot-first",
            "3",
        ])
        .unwrap_err();
        assert!(error.contains("only makes sense with --bots"), "{error}");
    }
}
