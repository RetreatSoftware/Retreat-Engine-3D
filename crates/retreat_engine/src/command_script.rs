//! Command scripts: text files of commands that run one line per frame.
//!
//! Determinism contract: when a script is loaded, every app update runs exactly one fixed
//! tick (`TimeUpdateStrategy::FixedTimesteps(1)`), except the very first update, where Bevy
//! starts its clock and runs none. The runner runs in `FixedUpdate`, so the N-th command
//! line always runs on fixed tick N (plus any `wait`), however fast the machine is.
//! A line that starts work finishing later (`snapshot`, `model.spawn`) holds the script through
//! [`PendingCommandWork`] until the work is done. While it holds, simulation time is paused
//! (`Time<Virtual>`), so no fixed tick runs and nothing that reads time (physics, animated
//! shaders) moves: pending work costs zero ticks, however long it takes on this machine.

use std::path::Path;
use std::time::Duration;

use bevy::platform::time::Instant;
use bevy::prelude::*;
use bevy::time::TimeUpdateStrategy;
use retreat_engine_api::{CommandOutcome, NetReplaying, parse_command_line, run_command_line};

use crate::PendingCommandWork;
use crate::builtin_commands::QuitRequested;
use crate::platform::SCRIPT_END_EXITS_APP;

/// How long a script waits for [`PendingCommandWork`] without progress before it fails.
/// Wall-clock time, not ticks: pending work (a GPU capture, a file read, a file watcher) runs in
/// real time, and a tick takes 3 ms on a GPU but 250 ms on a software renderer. It counts from
/// the start of the wait or the last progress (a piece finished, `note_progress`), so waiting for
/// many loads at once (`prefab.wait_loaded` over a whole city's art) fails only when nothing moves
/// for this long, not when the sum takes longer. The timeout only decides when a stuck script
/// gives up, so it does not affect what a passing script does.
pub const PENDING_WORK_TIMEOUT: Duration = Duration::from_secs(30);

/// A `wait_until` line that keeps failing logs where it stands every this many ticks (30 s at
/// 64 Hz): `<file>:<line>: still waiting after <n> of <max> ticks: <error>`.
pub const WAIT_UNTIL_REPORT_TICKS: u32 = 1920;

/// The script-level `wait_until` keyword (see `run_wait_until_line`).
const WAIT_UNTIL: &str = "wait_until";

/// A loaded script and how far it has run. Present as a resource only while the app
/// was launched with `--commands`.
#[derive(Resource, Debug, Clone)]
pub struct CommandScript {
    /// Shown in front of every error (`scripts/verify/a.cmds:3: ...`).
    source_name: String,
    lines: Vec<String>,
    next_line_index: usize,
    frames_to_wait: u32,
    /// 1-based number of the last line that ran (0 before the first).
    last_line_number: usize,
    /// When the script started waiting for [`PendingCommandWork`], or when that work last made
    /// progress; `None` while not waiting.
    waiting_for_work_since: Option<Instant>,
    /// [`PendingCommandWork::progress`] when `waiting_for_work_since` was last set.
    progress_seen: u64,
    /// See [`PENDING_WORK_TIMEOUT`]; tests shorten it with [`Self::with_pending_work_timeout`].
    pending_work_timeout: Duration,
    /// Ticks left for the `wait_until` line being retried; `None` when no such line is retrying.
    wait_until_budget: Option<u32>,
    /// The first error, with its `file:line` prefix. Once set, the script stops.
    failure: Option<String>,
}

impl CommandScript {
    pub fn from_text(source_name: impl Into<String>, text: &str) -> Self {
        Self {
            source_name: source_name.into(),
            lines: text.lines().map(String::from).collect(),
            next_line_index: 0,
            frames_to_wait: 0,
            last_line_number: 0,
            waiting_for_work_since: None,
            progress_seen: 0,
            pending_work_timeout: PENDING_WORK_TIMEOUT,
            wait_until_budget: None,
            failure: None,
        }
    }

    /// Reads a script file. Native only: in the browser there is no file system.
    pub fn read_file(path: &Path) -> Result<Self, String> {
        let text = std::fs::read_to_string(path)
            .map_err(|error| format!("cannot read command script `{}`: {error}", path.display()))?;
        Ok(Self::from_text(path.display().to_string(), &text))
    }

    /// Replaces [`PENDING_WORK_TIMEOUT`] for this script (tests use a short one).
    pub fn with_pending_work_timeout(mut self, timeout: Duration) -> Self {
        self.pending_work_timeout = timeout;
        self
    }

    /// The first error the script hit, if any (`file:line: message`).
    pub fn failure(&self) -> Option<&str> {
        self.failure.as_deref()
    }

    /// Returns the next line that is a command, with its 1-based line number,
    /// skipping blank and comment lines (they cost no frame).
    fn take_next_command_line(&mut self) -> Option<(usize, String)> {
        while self.next_line_index < self.lines.len() {
            let index = self.next_line_index;
            self.next_line_index += 1;
            let text = &self.lines[index];
            if parse_command_line(text).is_some() {
                return Some((index + 1, text.clone()));
            }
        }
        None
    }

    /// Where the script is: still running (with the last line that ran), passed (every line
    /// ran and `work_is_busy` is false), or failed. The browser bridge reports this.
    pub fn progress(&self, work_is_busy: bool) -> ScriptProgress {
        if let Some(failure) = &self.failure {
            return ScriptProgress::Failed(failure.clone());
        }
        let has_lines_left = self.lines[self.next_line_index..]
            .iter()
            .any(|line| parse_command_line(line).is_some());
        if has_lines_left || self.frames_to_wait > 0 || work_is_busy {
            ScriptProgress::Running {
                last_line: self.last_line_number,
            }
        } else {
            ScriptProgress::Passed
        }
    }

    /// Ends the script without a failure (after `quit`): no further line runs.
    fn end(&mut self) {
        self.next_line_index = self.lines.len();
        self.frames_to_wait = 0;
    }

    fn stop_with_failure(&mut self, message: String) {
        self.failure = Some(message);
        self.next_line_index = self.lines.len();
        self.frames_to_wait = 0;
    }
}

/// See [`CommandScript::progress`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ScriptProgress {
    Running { last_line: usize },
    Passed,
    Failed(String),
}

/// Marker resource (`--real-time`): the script runs one line per fixed tick of real time, instead of
/// one tick per frame as fast as frames come.
#[derive(Resource)]
pub struct RealTimeScript;

/// The system that runs script lines (in `FixedUpdate`). Other plugins order against it:
/// physics runs after it, so a body spawned by a line simulates in that same tick.
#[derive(SystemSet, Debug, Clone, PartialEq, Eq, Hash)]
pub struct CommandScriptSystems;

/// Runs a script: one line per fixed tick, on deterministic time.
pub(crate) struct CommandScriptPlugin {
    pub(crate) script: CommandScript,
}

impl Plugin for CommandScriptPlugin {
    fn build(&self, app: &mut App) {
        if !app.world().contains_resource::<RealTimeScript>() {
            app.insert_resource(TimeUpdateStrategy::FixedTimesteps(1));
        }
        app.insert_resource(self.script.clone())
            .add_systems(
                FixedUpdate,
                run_next_script_line.in_set(CommandScriptSystems),
            )
            .add_systems(Last, hold_time_while_script_waits);
    }
}

/// Runs at most one command line per fixed tick. On the first error it logs
/// `file:line: message`, stops the script and exits the app with an error code, so a failing
/// check fails the process (and CI). Waiting for [`PendingCommandWork`] is done by
/// [`hold_time_while_script_waits`], which stops ticks entirely while work is in flight.
fn run_next_script_line(world: &mut World) {
    // A network client that rewinds runs past ticks again; the script belongs to the present, and
    // what it did then is in the recorded inputs.
    if world
        .get_resource::<NetReplaying>()
        .is_some_and(|replaying| replaying.0)
    {
        return;
    }
    world.resource_scope(|world, mut script: Mut<CommandScript>| {
        if script.failure.is_some() {
            return;
        }
        // Failures of pending work are reported against the line that started it.
        let pending_failure = world.resource_mut::<PendingCommandWork>().take_failure();
        if let Some(failure) = pending_failure {
            let started_by_line = script.last_line_number;
            fail_script(world, &mut script, started_by_line, failure);
            return;
        }
        if world.resource::<PendingCommandWork>().is_busy() {
            // Work started outside the script; the hold system pauses time until it is done.
            return;
        }
        if script.frames_to_wait > 0 {
            script.frames_to_wait -= 1;
            return;
        }
        let Some((line_number, text)) = script.take_next_command_line() else {
            return;
        };
        script.last_line_number = line_number;
        if let Some(rest) = wait_until_rest(&text) {
            run_wait_until_line(world, &mut script, line_number, rest);
            return;
        }
        match run_command_line(world, &text) {
            Ok(CommandOutcome::Continue) => {
                if world.remove_resource::<QuitRequested>().is_some() {
                    script.end();
                }
            }
            Ok(CommandOutcome::WaitFrames(frames)) => script.frames_to_wait = frames,
            Err(error) => fail_script(world, &mut script, line_number, error),
        }
    });
}

/// The text after `wait_until` when `text` is a `wait_until` line.
fn wait_until_rest(text: &str) -> Option<&str> {
    let trimmed = text.trim_start();
    let rest = trimmed.strip_prefix(WAIT_UNTIL)?;
    (rest.is_empty() || rest.starts_with(char::is_whitespace)).then_some(rest.trim())
}

/// A script-level construct (not a registered command, because a command cannot run another
/// command): `wait_until <max_ticks> <command line...>` runs the command line on every tick until it
/// succeeds, so a script waits for a condition (`wait_until 1200 assert.net_joined`) instead of a
/// guessed number of ticks. If it still fails after `max_ticks` retries the script fails with the
/// command's own last error, prefixed with how long it waited.
fn run_wait_until_line(
    world: &mut World,
    script: &mut CommandScript,
    line_number: usize,
    rest: &str,
) {
    let usage = "usage: wait_until <max_ticks> <command line...>";
    let Some((max_text, inner)) = rest.split_once(char::is_whitespace) else {
        fail_script(
            world,
            script,
            line_number,
            format!("`wait_until` needs a tick limit and a command line; {usage}"),
        );
        return;
    };
    let Ok(max_ticks) = max_text.parse::<u32>() else {
        fail_script(
            world,
            script,
            line_number,
            format!("`wait_until` tick limit `{max_text}` is not a whole number; {usage}"),
        );
        return;
    };
    let budget = script.wait_until_budget.unwrap_or(max_ticks);
    match run_command_line(world, inner.trim()) {
        Ok(outcome) => {
            script.wait_until_budget = None;
            match outcome {
                CommandOutcome::Continue => {
                    if world.remove_resource::<QuitRequested>().is_some() {
                        script.end();
                    }
                }
                CommandOutcome::WaitFrames(frames) => script.frames_to_wait = frames,
            }
        }
        Err(error) if budget > 0 => {
            // Run this same line again on the next tick.
            script.wait_until_budget = Some(budget - 1);
            script.next_line_index -= 1;
            // A long wait says now and then where it stands, so a check that is killed while
            // waiting (a stuck network run) shows which line held it and why.
            let waited = max_ticks - budget + 1;
            if waited.is_multiple_of(WAIT_UNTIL_REPORT_TICKS) {
                info!(
                    "{}:{line_number}: still waiting after {waited} of {max_ticks} ticks: {error}",
                    script.source_name
                );
            }
        }
        Err(error) => {
            script.wait_until_budget = None;
            fail_script(
                world,
                script,
                line_number,
                format!("still failing after waiting {max_ticks} ticks: {error}"),
            );
        }
    }
}

/// Runs at the end of every update (`Last`). While [`PendingCommandWork`] is busy it pauses
/// `Time<Virtual>`: the next updates still load assets and render, but run no fixed tick and
/// advance no simulation time. When the work is done it unpauses, and the next update runs the
/// next tick. Fails the script if the work makes no progress for the (wall-clock) timeout.
fn hold_time_while_script_waits(world: &mut World) {
    world.resource_scope(|world, mut script: Mut<CommandScript>| {
        if script.failure.is_some() {
            return;
        }
        let pending = world.resource::<PendingCommandWork>();
        let is_busy = pending.is_busy();
        let progress = pending.progress();
        if progress != script.progress_seen {
            script.progress_seen = progress;
            script.waiting_for_work_since = None;
        }
        let mut virtual_time = world.resource_mut::<Time<Virtual>>();
        if !is_busy {
            virtual_time.unpause();
            script.waiting_for_work_since = None;
            return;
        }
        virtual_time.pause();
        let waiting_since = *script
            .waiting_for_work_since
            .get_or_insert_with(Instant::now);
        if waiting_since.elapsed() > script.pending_work_timeout {
            let started_by_line = script.last_line_number;
            let message = format!(
                "the work this line started did not finish within {:?} without progress \
                 (for `snapshot`: is a camera rendering to the window or offscreen image?)",
                script.pending_work_timeout
            );
            fail_script(world, &mut script, started_by_line, message);
        }
    });
}

/// Logs `file:line: message`, stops the script and (on native) asks the app to exit with an
/// error code; in the browser the page stays up and `__retreat.status()` reports the failure.
fn fail_script(
    world: &mut World,
    script: &mut CommandScript,
    line_number: usize,
    message: impl std::fmt::Display,
) {
    let located = format!("{}:{line_number}: {message}", script.source_name);
    error!("{located}");
    script.stop_with_failure(located);
    if SCRIPT_END_EXITS_APP {
        world.write_message(AppExit::error());
    }
}

/// Fails the running script against its last line, for errors found outside a command (a
/// shader that fails to compile on the GPU). Does nothing without a script, or when the script
/// has already failed (only the first error is reported).
pub(crate) fn fail_running_script(world: &mut World, message: impl std::fmt::Display) {
    if !world.contains_resource::<CommandScript>() {
        return;
    }
    world.resource_scope(|world, mut script: Mut<CommandScript>| {
        if script.failure.is_some() {
            return;
        }
        let line_number = script.last_line_number;
        fail_script(world, &mut script, line_number, message);
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn skips_blank_and_comment_lines_and_keeps_line_numbers() {
        let mut script = CommandScript::from_text("t.cmds", "# header\n\nwait 1\n  # note\nquit\n");
        assert_eq!(
            script.take_next_command_line(),
            Some((3, "wait 1".to_string()))
        );
        assert_eq!(
            script.take_next_command_line(),
            Some((5, "quit".to_string()))
        );
        assert_eq!(script.take_next_command_line(), None);
    }

    #[test]
    fn fail_running_script_reports_against_the_last_line_once() {
        let mut world = World::new();
        world.init_resource::<Messages<AppExit>>();
        let mut script = CommandScript::from_text("t.cmds", "wait 1\nquit\n");
        script.last_line_number = 1;
        world.insert_resource(script);
        fail_running_script(&mut world, "shader broke");
        fail_running_script(&mut world, "second error is ignored");
        assert_eq!(
            world.resource::<CommandScript>().failure(),
            Some("t.cmds:1: shader broke")
        );
    }

    #[test]
    fn fail_running_script_without_a_script_does_nothing() {
        let mut world = World::new();
        fail_running_script(&mut world, "shader broke");
        assert!(!world.contains_resource::<CommandScript>());
    }

    #[test]
    fn read_file_names_the_missing_file() {
        let error = CommandScript::read_file(Path::new("does/not/exist.cmds")).unwrap_err();
        assert!(
            error.contains("cannot read command script `does/not/exist.cmds`"),
            "{error}"
        );
    }
}
