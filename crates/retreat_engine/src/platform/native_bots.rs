//! Bot clients (crawler plan CE6, decided 2026-11-28): `--bots <count> --connect <url> --commands
//! <script> [--bot-first <number>]` runs `count` clients of one server in this process. Native only.
//!
//! **Each bot is a real client:** its own `App` with the game's plugins (exactly what a player's
//! process builds, headless and without a GPU), its own WebTransport connection and its own command
//! script, on its own thread. The script is the `--commands` file with every `{bot}` replaced by
//! the bot's number (`first`, `first + 1`, ...), so one script drives many players
//! (`account.login Bot{bot}`); its errors name `<file>#bot<number>:<line>`. Several processes run
//! more bots (`--bot-first 33` for the next 32). The seed of a bot is the launch seed plus its
//! number, so bots that pick at random pick differently, and each run the same way again.
//!
//! **Why threads and one schedule thread per bot:** a bot's systems run on its own thread
//! (single-threaded executors), so 32 bots do not fight over Bevy's shared task pools, and every
//! log line a bot makes carries its `bot{n=<number>}` span (the process sets up logging once;
//! bots have no log plugin and no sound device of their own: `RetreatEnginePlugin::bot`).
//!
//! **Pace:** a bot runs like a `--real-time` headless client (one frame per 1/128 s at most;
//! scripts tick with real time), because the server and the other players run in real time. It
//! does not predict: it takes every value the server sends as it comes
//! (`NetClient::takes_server_values`), so a correction costs no replay (32 predicting bots on one
//! PC fell ten times behind real time).
//!
//! **Exit:** when every bot's script has ended the process prints
//! `retreat-bots: <passed> of <count> bots passed` and exits 0, or 1 when any failed. The first
//! failure stops the other bots (a gate fails fast, like a single script).

use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use bevy::ecs::schedule::{Schedules, SingleThreadedExecutor};
use bevy::log::tracing_subscriber;
use bevy::prelude::*;

use super::native_transport;
use crate::{BotsLaunch, CommandScript, LaunchOptions, RetreatEnginePlugin};

/// The text the script placeholder `{bot}` becomes for bot `number`.
pub const BOT_NUMBER_PLACEHOLDER: &str = "{bot}";

/// The script of bot `number`: `template` with every [`BOT_NUMBER_PLACEHOLDER`] replaced.
pub fn bot_script_text(template: &str, number: u32) -> String {
    template.replace(BOT_NUMBER_PLACEHOLDER, &number.to_string())
}

/// Runs the bots of `bots` and returns the process's exit status.
pub(crate) fn run_bots(
    window_title: &str,
    add_game_plugins: fn(&mut App),
    options: &LaunchOptions,
    bots: BotsLaunch,
) -> AppExit {
    let Some(path) = options.commands_file.clone() else {
        eprintln!("{window_title}: --bots needs --commands");
        return AppExit::error();
    };
    let template = match std::fs::read_to_string(&path) {
        Ok(text) => text,
        Err(error) => {
            eprintln!(
                "{window_title}: cannot read the bot script `{}`: {error}",
                path.display()
            );
            return AppExit::error();
        }
    };
    set_up_logging();
    let last = bots.first + bots.count - 1;
    println!(
        "retreat-bots: starting {} bots (numbers {} to {last}), script `{}`",
        bots.count,
        bots.first,
        path.display()
    );
    let stop = Arc::new(AtomicBool::new(false));
    let threads: Vec<_> = (bots.first..=last)
        .map(|number| {
            let script = CommandScript::from_text(
                format!("{}#bot{number}", path.display()),
                &bot_script_text(&template, number),
            );
            let options = options.clone();
            let title = window_title.to_string();
            let stop = stop.clone();
            std::thread::Builder::new()
                .name(format!("bot{number}"))
                .spawn(move || {
                    let passed =
                        run_one_bot(&title, add_game_plugins, options, number, script, &stop);
                    if !passed {
                        stop.store(true, Ordering::Relaxed);
                    }
                    passed
                })
                .expect("the operating system starts a thread")
        })
        .collect();
    let passed = threads
        .into_iter()
        .map(|thread| thread.join().unwrap_or(false))
        .filter(|passed| *passed)
        .count();
    println!("retreat-bots: {passed} of {} bots passed", bots.count);
    if passed == bots.count as usize {
        AppExit::Success
    } else {
        AppExit::error()
    }
}

/// One bot: builds its app, runs it until its script ends (or another bot failed). True when its
/// script passed.
fn run_one_bot(
    window_title: &str,
    add_game_plugins: fn(&mut App),
    mut options: LaunchOptions,
    number: u32,
    script: CommandScript,
    stop: &AtomicBool,
) -> bool {
    let _span = info_span!("bot", n = number).entered();
    options.seed = options.seed.wrapping_add(u64::from(number));
    let mut engine = RetreatEnginePlugin::from_launch_options(window_title, &options, Some(script));
    engine.bot = true;
    let mut app = App::new();
    app.add_plugins(engine);
    add_game_plugins(&mut app);
    if let Err(message) = native_transport::install_net(&mut app, &options) {
        error!("bot {number}: {message}");
        return false;
    }
    // A bot takes the server's values as they come instead of predicting (module docs).
    if let Some(mut client) = app
        .world_mut()
        .get_resource_mut::<crate::net::client::NetClient>()
    {
        client.takes_server_values = true;
    }
    app.finish();
    app.cleanup();
    run_schedules_on_this_thread(&mut app);
    let frame = LaunchOptions::headless_frame_wait(true, true);
    loop {
        let started = Instant::now();
        app.update();
        if let Some(exit) = app.should_exit() {
            return exit.is_success();
        }
        if stop.load(Ordering::Relaxed) {
            info!("bot {number}: stopped, another bot failed");
            return false;
        }
        std::thread::sleep(frame.saturating_sub(started.elapsed()).max(Duration::ZERO));
    }
}

/// Gives every schedule of `app` a single-threaded executor (module docs: one thread per bot).
fn run_schedules_on_this_thread(app: &mut App) {
    let mut schedules = app.world_mut().resource_mut::<Schedules>();
    for (_, schedule) in schedules.iter_mut() {
        schedule.set_executor(SingleThreadedExecutor::new());
    }
}

/// The process's one log output (bots have no log plugin): Bevy's default filter, or `RUST_LOG`.
fn set_up_logging() {
    let filter = tracing_subscriber::EnvFilter::try_from_default_env().unwrap_or_else(|_| {
        tracing_subscriber::EnvFilter::new(
            "info,wgpu=error,naga=warn,bevy_extract::extract_resource=off",
        )
    });
    // A second subscriber (never expected here) is reported, not fatal.
    if let Err(error) = tracing_subscriber::fmt()
        .with_env_filter(filter)
        .with_ansi(false)
        .try_init()
    {
        eprintln!("retreat-bots: cannot set up logging: {error}");
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_placeholder_becomes_the_bot_number() {
        assert_eq!(
            bot_script_text("account.login Bot{bot}\nchat.say hi from {bot}\n", 7),
            "account.login Bot7\nchat.say hi from 7\n"
        );
        assert_eq!(bot_script_text("quit\n", 3), "quit\n");
    }
}
