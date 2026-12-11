// Command scripts: text files of commands that run one line per fixed tick.
//
// Determinism contract (ported from the Rust build, kept exactly): under a script every update runs exactly one
// fixed tick (AppRunner TimeMode::OneTickPerUpdate), EXCEPT the very first update, where the clock starts and no
// tick runs (AppRunner::set_first_update_runs_no_tick). The runner is a FixedUpdate system, so the N-th command
// line runs on fixed tick N (FixedTime::tick() == N inside it), plus ticks a `wait` adds, however fast the machine
// is. A line that starts work finishing later (`snapshot`, a model load) holds the script through
// PendingCommandWork: while it is busy VirtualTime is paused, so no fixed tick runs and nothing that reads time
// moves; pending work costs zero ticks however long it takes on this machine.
//
// Blank lines and `#` comments cost no tick. The first failing line logs `file:line: message`, stops the script and
// (native) asks the app to exit with code 1. Two script-level constructs are not commands: `wait_until <max_ticks>
// <command line...>` and `repeat_until <max_runs> <every_ticks> <condition...> do <action...>`
// (script_constructs.hpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_api/time.hpp"
#include "retreat_engine_api/world.hpp"
#include "retreat_engine_core/script_constructs.hpp"

namespace retreat::engine_core {

// How long a script waits for PendingCommandWork without progress before it fails. Wall-clock time, not ticks:
// pending work runs in real time and a tick takes 3 ms on a GPU but 250 ms on a software renderer. It counts from
// the start of the wait or the last progress, so waiting for many loads at once fails only when nothing moves for
// this long. Gaps between frames count as at most max_counted_frame_gap_ns each.
inline constexpr engine_api::DurationNs pending_work_timeout_ns = 30'000'000'000;
// One long frame is the process working, not a stuck load (decided 2026-12-08, the check runner's parallel browser
// stall: placing the mines' art took one 30 s frame). A load that is really stuck still fails after 30 s at any
// frame rate above one a second.
inline constexpr engine_api::DurationNs max_counted_frame_gap_ns = 1'000'000'000;
// A `wait_until` line that keeps failing logs where it stands every this many ticks (30 s at 64 Hz).
inline constexpr std::uint32_t wait_until_report_ticks = 1920;

// Where the script is: still running (with the last line that ran), passed (every line ran and no work is busy) or
// failed. The browser bridge reports this as JSON (script_status.hpp).
struct ScriptProgress {
    enum class Kind : std::uint8_t { Running, Passed, Failed };

    Kind kind = Kind::Running;
    // 1-based number of the last line that ran (Running).
    std::size_t last_line = 0;
    // `file:line: message` (Failed).
    std::string failure;

    [[nodiscard]] bool operator==(const ScriptProgress&) const = default;
};

// The frames seen while a script waits for PendingCommandWork, for the timeout and its message.
class WaitFrames {
public:
    // One frame passed; `real_delta_ns` is the wall-clock time since the previous frame (not counted for the first).
    void frame(engine_api::DurationNs real_delta_ns);
    [[nodiscard]] engine_api::DurationNs counted_ns() const {
        return counted_ns_;
    }
    [[nodiscard]] engine_api::DurationNs longest_gap_ns() const {
        return longest_gap_ns_;
    }
    // "412 frames ran meanwhile, the longest gap between two 0.1 s"
    [[nodiscard]] std::string describe() const;

private:
    std::uint32_t frames_ = 0;
    engine_api::DurationNs longest_gap_ns_ = 0;
    engine_api::DurationNs counted_ns_ = 0;
};

struct ScriptError {
    std::string message;
};

// A loaded script and how far it has run. A resource, present only while the app was launched with `--commands`.
// The public functions after `from_text` are for the runner in command_script.cpp and its tests.
class CommandScript {
public:
    // `source_name` is shown in front of every error (`scripts/verify/a.cmds:3: ...`).
    [[nodiscard]] static CommandScript from_text(std::string source_name, std::string_view text);
    // Native only (the browser fetches the text itself). The error names the path.
    [[nodiscard]] static std::expected<CommandScript, ScriptError> read_file(const std::filesystem::path& path);

    // Replaces pending_work_timeout_ns for this script (tests use a short one).
    void set_pending_work_timeout_ns(engine_api::DurationNs timeout_ns) {
        pending_work_timeout_ns_ = timeout_ns;
    }
    [[nodiscard]] const std::optional<std::string>& failure() const {
        return failure_;
    }
    [[nodiscard]] const std::string& source_name() const {
        return source_name_;
    }
    [[nodiscard]] std::size_t last_line_number() const {
        return last_line_number_;
    }
    [[nodiscard]] ScriptProgress progress(bool work_is_busy) const;

    // ---- runner internals ----
    struct NextLine {
        std::size_t number = 0;  // 1-based
        std::string text;
    };
    // The next line that is a command, skipping blank and comment lines (they cost no tick).
    [[nodiscard]] std::optional<NextLine> take_next_command_line();
    // Runs the line just taken again on the next tick (wait_until / repeat_until).
    void retry_line();
    void set_last_line_number(std::size_t number) {
        last_line_number_ = number;
    }
    // Ends the script without a failure (after `quit`): no further line runs.
    void end();
    void stop_with_failure(std::string message);

    std::uint32_t ticks_to_wait = 0;
    std::optional<std::uint32_t> wait_until_budget;
    std::optional<RepeatUntilState> repeat_until;
    // PendingCommandWork::progress() when the current wait started or last made progress.
    std::uint64_t progress_seen = 0;
    WaitFrames wait_frames;

    [[nodiscard]] engine_api::DurationNs timeout_ns() const {
        return pending_work_timeout_ns_;
    }

private:
    std::string source_name_;
    std::vector<std::string> lines_;
    std::size_t next_line_index_ = 0;
    std::size_t last_line_number_ = 0;
    engine_api::DurationNs pending_work_timeout_ns_ = pending_work_timeout_ns;
    // The first error, with its `file:line` prefix. Once set, the script stops.
    std::optional<std::string> failure_;
};

// Names of the systems and the set other modules order against (physics runs after the script line of its tick, so a
// body spawned by a line simulates in that same tick).
inline constexpr std::string_view command_script_set = "command_script.systems";
inline constexpr std::string_view command_script_run_system = "command_script.run_next_line";
inline constexpr std::string_view command_script_hold_system = "command_script.hold_time";

// Inserts the script resource and its systems (FixedUpdate runner in `command_script_set`, Last hold). Requires
// install_engine_commands (PendingCommandWork). The caller sets the runner's mode: OneTickPerUpdate and
// set_first_update_runs_no_tick(true) unless the script runs on real time (--real-time).
void install_command_script(engine_api::App& app, CommandScript script);

// The systems themselves, public for tests.
void run_next_script_line(engine_api::World& world);
void hold_time_while_script_waits(engine_api::World& world);

// Logs `file:line: message`, stops the script and (native) asks the app to exit with failure. Does nothing without a
// script, or when it already failed (only the first error is reported). For errors found outside a command (a
// shader that fails to compile on the GPU), reported against the script's last line.
void fail_running_script(engine_api::World& world, std::string_view message);

// The script's progress, nullopt when no script was launched. What the browser bridge reads.
[[nodiscard]] std::optional<ScriptProgress> script_progress(engine_api::World& world);

}  // namespace retreat::engine_core
