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
/// gives up, so it does not affect what a passing script does. The time is counted between frames,
/// each gap at most [`MAX_COUNTED_FRAME_GAP`].
pub const PENDING_WORK_TIMEOUT: Duration = Duration::from_secs(30);

/// A gap between two frames counts towards [`PENDING_WORK_TIMEOUT`] as at most this long (decided
/// 2026-12-08, the check runner's parallel browser stall). One long frame is the process working,
/// not a stuck load: placing the mines' art spawns hundreds of meshes whose shaders compile
/// synchronously under a script, and with four native checks and four browser pages on the PC that
/// one frame took 30.6 s and failed the script (`2 frames ran meanwhile`). A load that is really
/// stuck still fails after 30 s at any frame rate above one a second; a process that draws a frame
/// every few seconds gets proportionally longer.
pub const MAX_COUNTED_FRAME_GAP: Duration = Duration::from_secs(1);

/// A `wait_until` line that keeps failing logs where it stands every this many ticks (30 s at
/// 64 Hz): `<file>:<line>: still waiting after <n> of <max> ticks: <error>`.
pub const WAIT_UNTIL_REPORT_TICKS: u32 = 1920;

/// The script-level `wait_until` keyword (see `run_wait_until_line`).
const WAIT_UNTIL: &str = "wait_until";

/// The script-level `repeat_until` keyword (see `run_repeat_until_line`).
const REPEAT_UNTIL: &str = "repeat_until";

/// Separates the condition from the action in a `repeat_until` line.
const REPEAT_UNTIL_DO: &str = " do ";

/// How far a `repeat_until` line has got: how often its action ran and the ticks since the last run.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct RepeatUntilState {
    runs: u32,
    ticks_since_run: u32,
}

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
    /// [`PendingCommandWork::progress`] when the current wait started or last made progress.
    progress_seen: u64,
    /// The frames of the current wait for [`PendingCommandWork`] (since its start or its last
    /// progress; empty while not waiting): the time counted towards the timeout, and the frame
    /// count and longest gap the timeout message names, so a busy process (few long frames) is told
    /// from a stuck load (many frames, nothing finishing).
    wait_frames: WaitFrames,
    /// See [`PENDING_WORK_TIMEOUT`]; tests shorten it with [`Self::with_pending_work_timeout`].
    pending_work_timeout: Duration,
    /// Ticks left for the `wait_until` line being retried; `None` when no such line is retrying.
    wait_until_budget: Option<u32>,
    /// The `repeat_until` line being repeated; `None` when no such line is running.
    repeat_until: Option<RepeatUntilState>,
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
            progress_seen: 0,
            wait_frames: WaitFrames::default(),
            pending_work_timeout: PENDING_WORK_TIMEOUT,
            wait_until_budget: None,
            repeat_until: None,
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
        if let Some(rest) = keyword_rest(&text, REPEAT_UNTIL) {
            run_repeat_until_line(world, &mut script, line_number, rest);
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
    keyword_rest(text, WAIT_UNTIL)
}

/// The text after `keyword` when `text` starts with that whole word.
fn keyword_rest<'a>(text: &'a str, keyword: &str) -> Option<&'a str> {
    let trimmed = text.trim_start();
    let rest = trimmed.strip_prefix(keyword)?;
    (rest.is_empty() || rest.starts_with(char::is_whitespace)).then_some(rest.trim())
}

/// A parsed `repeat_until <max_runs> <every_ticks> <condition line...> do <action line...>`.
#[derive(Debug, Clone, PartialEq, Eq)]
struct RepeatUntilLine<'a> {
    max_runs: u32,
    every_ticks: u32,
    condition: &'a str,
    action: &'a str,
}

/// Parses the text after `repeat_until`; the error says what is wrong and shows the usage.
fn parse_repeat_until(rest: &str) -> Result<RepeatUntilLine<'_>, String> {
    let usage =
        "usage: repeat_until <max_runs> <every_ticks> <condition line...> do <action line...>";
    let mut words = rest.splitn(3, char::is_whitespace);
    let (Some(max_text), Some(every_text), Some(lines)) =
        (words.next(), words.next(), words.next())
    else {
        return Err(format!(
            "`repeat_until` needs a run limit, a tick spacing and two command lines; {usage}"
        ));
    };
    let max_runs = max_text
        .parse::<u32>()
        .ok()
        .filter(|runs| *runs > 0)
        .ok_or_else(|| {
            format!("`repeat_until` run limit `{max_text}` is not a whole number above 0; {usage}")
        })?;
    let every_ticks = every_text
        .parse::<u32>()
        .ok()
        .filter(|ticks| *ticks > 0)
        .ok_or_else(|| format!("`repeat_until` spacing `{every_text}` is not a whole number of ticks above 0; {usage}"))?;
    let Some((condition, action)) = lines.split_once(REPEAT_UNTIL_DO) else {
        return Err(format!(
            "`repeat_until` needs ` do ` between the condition and the action; {usage}"
        ));
    };
    let (condition, action) = (condition.trim(), action.trim());
    if condition.is_empty() || action.is_empty() {
        return Err(format!(
            "`repeat_until` needs a condition before ` do ` and an action after it; {usage}"
        ));
    }
    Ok(RepeatUntilLine {
        max_runs,
        every_ticks,
        condition,
        action,
    })
}

/// What a `repeat_until` line does on one tick, decided from its state alone (pure, tested).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum RepeatUntilStep {
    /// The condition holds: the line is done.
    Done,
    /// Run the action now.
    Run,
    /// Wait: the last run is less than `every_ticks` ago.
    Wait,
    /// The action ran `max_runs` times, the last `every_ticks` ago, and the condition still fails.
    GiveUp,
}

fn repeat_until_step(
    condition_holds: bool,
    state: Option<RepeatUntilState>,
    max_runs: u32,
    every_ticks: u32,
) -> RepeatUntilStep {
    if condition_holds {
        return RepeatUntilStep::Done;
    }
    match state {
        None => RepeatUntilStep::Run,
        Some(state) if state.ticks_since_run < every_ticks => RepeatUntilStep::Wait,
        Some(state) if state.runs >= max_runs => RepeatUntilStep::GiveUp,
        Some(_) => RepeatUntilStep::Run,
    }
}

/// A script-level construct like `wait_until`: `repeat_until <max_runs> <every_ticks> <condition>
/// do <action>` checks the condition every tick and runs the action at once and then every
/// `every_ticks` ticks until the condition succeeds, so a script acts like a player who stops when
/// the goal is reached (swing until the monster is dead) instead of a fixed number of times. The
/// action never runs once the condition holds. If the condition still fails `every_ticks` after
/// the `max_runs`-th run, the script fails with the condition's own last error.
fn run_repeat_until_line(
    world: &mut World,
    script: &mut CommandScript,
    line_number: usize,
    rest: &str,
) {
    let line = match parse_repeat_until(rest) {
        Ok(line) => line,
        Err(error) => {
            script.repeat_until = None;
            fail_script(world, script, line_number, error);
            return;
        }
    };
    let condition = run_command_line(world, line.condition);
    let state = script.repeat_until;
    match repeat_until_step(condition.is_ok(), state, line.max_runs, line.every_ticks) {
        RepeatUntilStep::Done => {
            script.repeat_until = None;
        }
        RepeatUntilStep::GiveUp => {
            script.repeat_until = None;
            let error = condition
                .err()
                .map(|error| error.to_string())
                .unwrap_or_default();
            fail_script(
                world,
                script,
                line_number,
                format!(
                    "still failing after running `{}` {} times, {} ticks apart: {error}",
                    line.action, line.max_runs, line.every_ticks
                ),
            );
        }
        RepeatUntilStep::Wait => {
            let state = state.expect("a waiting repeat_until has run its action");
            script.repeat_until = Some(RepeatUntilState {
                runs: state.runs,
                ticks_since_run: state.ticks_since_run + 1,
            });
            script.next_line_index -= 1;
        }
        RepeatUntilStep::Run => {
            if let Err(error) = run_command_line(world, line.action) {
                script.repeat_until = None;
                fail_script(world, script, line_number, error);
                return;
            }
            let runs = state.map_or(0, |state| state.runs) + 1;
            script.repeat_until = Some(RepeatUntilState {
                runs,
                ticks_since_run: 1,
            });
            script.next_line_index -= 1;
        }
    }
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
            script.wait_frames = WaitFrames::default();
        }
        let mut virtual_time = world.resource_mut::<Time<Virtual>>();
        if !is_busy {
            virtual_time.unpause();
            script.wait_frames = WaitFrames::default();
            return;
        }
        virtual_time.pause();
        script.wait_frames.frame_at(Instant::now());
        if script.wait_frames.counted > script.pending_work_timeout {
            let started_by_line = script.last_line_number;
            let message = format!(
                "the work this line started did not finish within {:?} without progress \
                 (gaps between frames counted as at most {:?}); {} \
                 (for `snapshot`: is a camera rendering to the window or offscreen image?)",
                script.pending_work_timeout,
                MAX_COUNTED_FRAME_GAP,
                script.wait_frames.describe()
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
    fn repeat_until_parses_its_numbers_and_both_lines() {
        assert_eq!(
            parse_repeat_until("3 106 assert.progress me 1 20 do net.send melee.swing 0 0 0"),
            Ok(RepeatUntilLine {
                max_runs: 3,
                every_ticks: 106,
                condition: "assert.progress me 1 20",
                action: "net.send melee.swing 0 0 0",
            })
        );
        for (bad, says) in [
            ("3 106 assert.x", "needs ` do `"),
            ("0 106 a do b", "run limit `0`"),
            ("3 x a do b", "spacing `x`"),
            ("3", "needs a run limit"),
        ] {
            let error = parse_repeat_until(bad).unwrap_err();
            assert!(error.contains(says), "{bad}: {error}");
        }
    }

    #[test]
    fn repeat_until_runs_at_once_then_every_n_ticks_and_gives_up_after_the_last_wait() {
        let mut state = None;
        let mut ticks_with_a_run = Vec::new();
        let mut gave_up_at = None;
        for tick in 0..20 {
            match repeat_until_step(false, state, 3, 4) {
                RepeatUntilStep::Run => {
                    ticks_with_a_run.push(tick);
                    let runs = state.map_or(0, |s: RepeatUntilState| s.runs) + 1;
                    state = Some(RepeatUntilState {
                        runs,
                        ticks_since_run: 1,
                    });
                }
                RepeatUntilStep::Wait => {
                    let s = state.unwrap();
                    state = Some(RepeatUntilState {
                        runs: s.runs,
                        ticks_since_run: s.ticks_since_run + 1,
                    });
                }
                RepeatUntilStep::GiveUp => {
                    gave_up_at = Some(tick);
                    break;
                }
                RepeatUntilStep::Done => unreachable!(),
            }
        }
        assert_eq!(ticks_with_a_run, vec![0, 4, 8]);
        assert_eq!(gave_up_at, Some(12));
    }

    #[test]
    fn repeat_until_never_runs_the_action_once_the_condition_holds() {
        let waiting = Some(RepeatUntilState {
            runs: 1,
            ticks_since_run: 9,
        });
        assert_eq!(repeat_until_step(true, None, 3, 4), RepeatUntilStep::Done);
        assert_eq!(
            repeat_until_step(true, waiting, 3, 4),
            RepeatUntilStep::Done
        );
    }

    #[test]
    fn a_repeat_until_line_stops_when_its_condition_holds_and_fails_with_a_clear_message() {
        // A world where `counter.add` counts and `counter.at_least N` holds once it reached N.
        use retreat_engine_api::CommandRegistry;
        #[derive(Resource, Default)]
        struct Counter(u32);
        fn world_with_counter() -> World {
            let mut world = World::new();
            world.init_resource::<Counter>();
            world.init_resource::<PendingCommandWork>();
            world.init_resource::<Messages<AppExit>>();
            let mut registry = CommandRegistry::default();
            registry.register(
                "counter.add",
                "adds one",
                |world: &mut World, _args: &retreat_engine_api::CommandArgs| {
                    world.resource_mut::<Counter>().0 += 1;
                    Ok(CommandOutcome::Continue)
                },
            );
            registry.register(
                "counter.at_least",
                "holds at N",
                |world: &mut World, args: &retreat_engine_api::CommandArgs| {
                    let wanted: u32 = args.rest(0)[0].parse().unwrap();
                    let count = world.resource::<Counter>().0;
                    if count >= wanted {
                        Ok(CommandOutcome::Continue)
                    } else {
                        Err(args.failure(format!("counter at {count}, wanted {wanted}")))
                    }
                },
            );
            world.insert_resource(registry);
            world
        }
        fn run(world: &mut World, ticks: u32) {
            for _ in 0..ticks {
                run_next_script_line(world);
            }
        }

        let mut world = world_with_counter();
        world.insert_resource(CommandScript::from_text(
            "t.cmds",
            "repeat_until 5 3 counter.at_least 2 do counter.add\n",
        ));
        run(&mut world, 30);
        assert_eq!(
            world.resource::<Counter>().0,
            2,
            "two runs reached the goal, no third"
        );
        assert_eq!(world.resource::<CommandScript>().failure(), None);

        let mut world = world_with_counter();
        world.insert_resource(CommandScript::from_text(
            "t.cmds",
            "repeat_until 2 3 counter.at_least 9 do counter.add\n",
        ));
        run(&mut world, 30);
        assert_eq!(world.resource::<Counter>().0, 2);
        let failure = world
            .resource::<CommandScript>()
            .failure()
            .unwrap()
            .to_string();
        assert!(
            failure.starts_with(
                "t.cmds:1: still failing after running `counter.add` 2 times, 3 ticks apart: "
            ) && failure.contains("counter at 2, wanted 9"),
            "{failure}"
        );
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

/// Frames seen while a script waits for [`PendingCommandWork`], for the timeout message.
#[derive(Debug, Clone, Default)]
struct WaitFrames {
    frames: u32,
    last_frame: Option<Instant>,
    longest_gap: Duration,
    /// The time counted towards [`PENDING_WORK_TIMEOUT`]: every gap between two frames, each at
    /// most [`MAX_COUNTED_FRAME_GAP`].
    counted: Duration,
}

impl WaitFrames {
    fn frame_at(&mut self, now: Instant) {
        self.frames += 1;
        if let Some(last) = self.last_frame {
            let gap = now.saturating_duration_since(last);
            self.longest_gap = self.longest_gap.max(gap);
            self.counted += gap.min(MAX_COUNTED_FRAME_GAP);
        }
        self.last_frame = Some(now);
    }

    /// `"412 frames ran meanwhile, the longest gap between two 0.1 s"`.
    fn describe(&self) -> String {
        format!(
            "{} frames ran meanwhile, the longest gap between two {:.1} s",
            self.frames,
            self.longest_gap.as_secs_f32()
        )
    }
}

#[cfg(test)]
mod wait_frames_tests {
    use super::*;

    #[test]
    fn the_wait_counts_frames_and_the_longest_gap() {
        let start = Instant::now();
        let mut frames = WaitFrames::default();
        frames.frame_at(start);
        frames.frame_at(start + Duration::from_millis(100));
        frames.frame_at(start + Duration::from_millis(2600));
        assert_eq!(frames.frames, 3);
        assert_eq!(frames.longest_gap, Duration::from_millis(2500));
        // The 2.5 s frame counts as 1 s: one long frame is the process working.
        assert_eq!(frames.counted, Duration::from_millis(1100));
        assert_eq!(
            frames.describe(),
            "3 frames ran meanwhile, the longest gap between two 2.5 s"
        );
    }
}
