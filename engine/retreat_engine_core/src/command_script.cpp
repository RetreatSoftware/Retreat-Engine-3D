#include "retreat_engine_core/command_script.hpp"

#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

#include "retreat_engine_api/command_line.hpp"
#include "retreat_engine_api/command_parse.hpp"
#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_core/app_exit.hpp"
#include "retreat_engine_core/builtin_commands.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_core/platform_traits.hpp"

namespace retreat::engine_core {

using engine_api::CommandOutcome;
using engine_api::DurationNs;
using engine_api::parse_command_line;
using engine_api::run_command_line;
using engine_api::TickContext;
using engine_api::TickKind;
using engine_api::VirtualTime;
using engine_api::World;

namespace {

// Rust's `{:?}` of a Duration: "30s", "1.5s", "50ms", "2.5µs", "7ns".
std::string describe_duration(DurationNs nanoseconds) {
    struct Unit {
        DurationNs size;
        std::string_view suffix;
    };
    constexpr std::array<Unit, 4> units{Unit{.size = 1'000'000'000, .suffix = "s"},
                                        Unit{.size = 1'000'000, .suffix = "ms"},
                                        Unit{.size = 1'000, .suffix = "\xC2\xB5s"}, Unit{.size = 1, .suffix = "ns"}};
    for (const Unit& unit : units) {
        if (nanoseconds >= unit.size || unit.size == 1) {
            const DurationNs whole = nanoseconds / unit.size;
            DurationNs fraction = nanoseconds % unit.size;
            std::string text = std::to_string(whole);
            if (fraction != 0) {
                std::string digits = std::to_string(fraction);
                digits.insert(0, std::to_string(unit.size).size() - 1 - digits.size(), '0');
                while (!digits.empty() && digits.back() == '0') {
                    digits.pop_back();
                }
                text += "." + digits;
            }
            text += unit.suffix;
            return text;
        }
    }
    return "0ns";
}

void fail_script(World& world, CommandScript& script, std::size_t line_number, std::string_view message) {
    if (script.failure()) {
        return;  // Only the first error is reported (a handler may have failed the script itself).
    }
    std::string located = script.source_name() + ":" + std::to_string(line_number) + ": " + std::string(message);
    log_error(world, located);
    script.stop_with_failure(std::move(located));
    if (script_end_exits_app) {
        request_exit_failure(world);
    }
}

// After a command or construct succeeded: `quit` ends the script, `wait` idles it.
void apply_outcome(World& world, CommandScript& script, const CommandOutcome& outcome) {
    script.ticks_to_wait = outcome.wait_frames;
    // As in the Rust runner, a pending `quit` is looked at only after a line that does not wait.
    if (auto* quit = world.try_resource<QuitRequested>();
        outcome.wait_frames == 0 && quit != nullptr && quit->pending) {
        quit->pending = false;
        script.end();
    }
}

// `repeat_until <max_runs> <every_ticks> <condition> do <action>`: checks the condition every tick and runs the
// action at once and then every `every_ticks` ticks until the condition succeeds, so a script acts like a player
// who stops when the goal is reached instead of a fixed number of times. The action never runs once the condition
// holds. If the condition still fails `every_ticks` after the `max_runs`-th run, the script fails with the
// condition's own last error.
void run_repeat_until_line(World& world, CommandScript& script, std::size_t line_number, std::string_view rest) {
    const auto line = parse_repeat_until(rest);
    if (!line) {
        script.repeat_until.reset();
        fail_script(world, script, line_number, line.error());
        return;
    }
    const auto condition = run_command_line(world, line->condition);
    const std::optional<RepeatUntilState> state = script.repeat_until;
    switch (repeat_until_step(condition.has_value(), state, line->max_runs, line->every_ticks)) {
        case RepeatUntilStep::Done:
            script.repeat_until.reset();
            return;
        case RepeatUntilStep::GiveUp: {
            script.repeat_until.reset();
            const std::string error = condition ? std::string() : condition.error().message;
            fail_script(world, script, line_number,
                        "still failing after running `" + line->action + "` " + std::to_string(line->max_runs) +
                            " times, " + std::to_string(line->every_ticks) + " ticks apart: " + error);
            return;
        }
        case RepeatUntilStep::Wait:
            script.repeat_until = RepeatUntilState{.runs = state ? state->runs : 0U,
                                                   .ticks_since_run = (state ? state->ticks_since_run : 0U) + 1U};
            script.retry_line();
            return;
        case RepeatUntilStep::Run: {
            if (const auto action = run_command_line(world, line->action); !action) {
                script.repeat_until.reset();
                fail_script(world, script, line_number, action.error().message);
                return;
            }
            const std::uint32_t runs = (state ? state->runs : 0U) + 1U;
            script.repeat_until = RepeatUntilState{.runs = runs, .ticks_since_run = 1};
            script.retry_line();
            return;
        }
    }
}

// `wait_until <max_ticks> <command line...>` runs the command line on every tick until it succeeds, so a script
// waits for a condition (`wait_until 1200 assert.net_joined`) instead of a guessed number of ticks. If it still
// fails after `max_ticks` retries the script fails with the command's own last error, prefixed with how long it
// waited.
void run_wait_until_line(World& world, CommandScript& script, std::size_t line_number, std::string_view rest) {
    constexpr std::string_view usage = "usage: wait_until <max_ticks> <command line...>";
    const auto split = engine_api::split_once_white_space(rest);
    if (!split) {
        fail_script(world, script, line_number,
                    "`wait_until` needs a tick limit and a command line; " + std::string(usage));
        return;
    }
    const auto max_ticks = engine_api::parse_command_value<std::uint32_t>(split->before);
    if (!max_ticks) {
        fail_script(world, script, line_number,
                    "`wait_until` tick limit `" + std::string(split->before) + "` is not a whole number; " +
                        std::string(usage));
        return;
    }
    const std::uint32_t budget = script.wait_until_budget.value_or(*max_ticks);
    const auto result = run_command_line(world, engine_api::trim_white_space(split->after));
    if (result) {
        script.wait_until_budget.reset();
        apply_outcome(world, script, *result);
    } else if (budget > 0) {
        // Run this same line again on the next tick.
        script.wait_until_budget = budget - 1;
        script.retry_line();
        // A long wait says now and then where it stands, so a check killed while waiting (a stuck network run)
        // shows which line held it and why.
        const std::uint32_t waited = *max_ticks - budget + 1;
        if (waited % wait_until_report_ticks == 0) {
            log_info(world, script.source_name() + ":" + std::to_string(line_number) + ": still waiting after " +
                                std::to_string(waited) + " of " + std::to_string(*max_ticks) +
                                " ticks: " + result.error().message);
        }
    } else {
        script.wait_until_budget.reset();
        fail_script(world, script, line_number,
                    "still failing after waiting " + std::to_string(*max_ticks) + " ticks: " + result.error().message);
    }
}

}  // namespace

void WaitFrames::frame(DurationNs real_delta_ns) {
    ++frames_;
    if (frames_ == 1) {
        return;
    }
    const DurationNs gap = real_delta_ns < 0 ? 0 : real_delta_ns;
    longest_gap_ns_ = gap > longest_gap_ns_ ? gap : longest_gap_ns_;
    counted_ns_ += gap < max_counted_frame_gap_ns ? gap : max_counted_frame_gap_ns;
}

std::string WaitFrames::describe() const {
    // Rust prints `{:.1}` of `Duration::as_secs_f32()`: whole seconds plus nanoseconds, summed in f32.
    const DurationNs whole_seconds = longest_gap_ns_ / 1'000'000'000;
    const DurationNs sub_second_ns = longest_gap_ns_ % 1'000'000'000;
    const float seconds = static_cast<float>(whole_seconds) + static_cast<float>(sub_second_ns) / 1e9F;
    std::array<char, 32> buffer{};
    const auto written =
        std::to_chars(buffer.data(), buffer.data() + buffer.size(), seconds, std::chars_format::fixed, 1);
    const std::string text(buffer.data(), written.ptr);
    return std::to_string(frames_) + " frames ran meanwhile, the longest gap between two " + text + " s";
}

CommandScript CommandScript::from_text(std::string source_name, std::string_view text) {
    CommandScript script;
    script.source_name_ = std::move(source_name);
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        const bool last = end == std::string_view::npos;
        std::string_view line = text.substr(start, last ? std::string_view::npos : end - start);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        script.lines_.emplace_back(line);
        if (last) {
            break;
        }
        start = end + 1;
    }
    return script;
}

std::expected<CommandScript, ScriptError> CommandScript::read_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::error_code ignored;
        const bool exists = std::filesystem::exists(path, ignored);
        return std::unexpected(
            ScriptError{.message = "cannot read command script `" + path.string() +
                                   "`: " + (exists ? "the file cannot be opened" : "the file does not exist")});
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return from_text(path.string(), text);
}

ScriptProgress CommandScript::progress(bool work_is_busy) const {
    if (failure_) {
        return ScriptProgress{
            .kind = ScriptProgress::Kind::Failed, .last_line = last_line_number_, .failure = *failure_};
    }
    bool has_lines_left = false;
    for (std::size_t index = next_line_index_; index < lines_.size() && !has_lines_left; ++index) {
        has_lines_left = parse_command_line(lines_[index]).has_value();
    }
    if (has_lines_left || ticks_to_wait > 0 || work_is_busy) {
        return ScriptProgress{.kind = ScriptProgress::Kind::Running, .last_line = last_line_number_, .failure = {}};
    }
    return ScriptProgress{.kind = ScriptProgress::Kind::Passed, .last_line = last_line_number_, .failure = {}};
}

std::optional<CommandScript::NextLine> CommandScript::take_next_command_line() {
    while (next_line_index_ < lines_.size()) {
        const std::size_t index = next_line_index_;
        ++next_line_index_;
        if (parse_command_line(lines_[index]).has_value()) {
            return NextLine{.number = index + 1, .text = lines_[index]};
        }
    }
    return std::nullopt;
}

void CommandScript::retry_line() {
    --next_line_index_;
}

void CommandScript::end() {
    next_line_index_ = lines_.size();
    ticks_to_wait = 0;
}

void CommandScript::stop_with_failure(std::string message) {
    failure_ = std::move(message);
    next_line_index_ = lines_.size();
    ticks_to_wait = 0;
}

// Runs at most one command line per fixed tick. On the first error it logs `file:line: message`, stops the script
// and exits the app with an error code, so a failing check fails the process (and CI). Waiting for
// PendingCommandWork is done by hold_time_while_script_waits, which stops ticks entirely while work is in flight.
void run_next_script_line(World& world) {
    // A network client that rewinds runs past ticks again; the script belongs to the present, and what it did
    // then is in the recorded inputs. Catch-up ticks are live: they run script lines.
    if (world.resource<TickContext>().kind == TickKind::Replay) {
        return;
    }
    auto& script = world.resource<CommandScript>();
    if (script.failure()) {
        return;
    }
    auto& pending = world.resource<PendingCommandWork>();
    // Failures of pending work are reported against the line that started it.
    if (auto failure = pending.take_failure()) {
        fail_script(world, script, script.last_line_number(), *failure);
        return;
    }
    if (pending.is_busy()) {
        // Work started outside the script; the hold system pauses time until it is done.
        return;
    }
    if (script.ticks_to_wait > 0) {
        --script.ticks_to_wait;
        return;
    }
    const auto next = script.take_next_command_line();
    if (!next) {
        return;
    }
    script.set_last_line_number(next->number);
    if (const auto rest = keyword_rest(next->text, wait_until_keyword)) {
        run_wait_until_line(world, script, next->number, *rest);
        return;
    }
    if (const auto rest = keyword_rest(next->text, repeat_until_keyword)) {
        run_repeat_until_line(world, script, next->number, *rest);
        return;
    }
    const auto result = run_command_line(world, next->text);
    if (result) {
        apply_outcome(world, script, *result);
    } else {
        fail_script(world, script, next->number, result.error().message);
    }
}

// Runs at the end of every update (Last). While PendingCommandWork is busy it pauses VirtualTime: the next updates
// still load assets and render, but run no fixed tick and advance no simulation time. When the work is done it
// resumes, and the next update runs the next tick. Fails the script if the work makes no progress for the
// (wall-clock) timeout.
void hold_time_while_script_waits(World& world) {
    auto& script = world.resource<CommandScript>();
    if (script.failure()) {
        return;
    }
    auto& pending = world.resource<PendingCommandWork>();
    const bool is_busy = pending.is_busy();
    if (pending.progress() != script.progress_seen) {
        script.progress_seen = pending.progress();
        script.wait_frames = WaitFrames();
    }
    auto& virtual_time = world.resource<VirtualTime>();
    if (!is_busy) {
        virtual_time.resume();
        script.wait_frames = WaitFrames();
        return;
    }
    virtual_time.pause();
    script.wait_frames.frame(world.resource<engine_api::RealTime>().delta_ns());
    if (script.wait_frames.counted_ns() > script.timeout_ns()) {
        const std::string message =
            "the work this line started did not finish within " + describe_duration(script.timeout_ns()) +
            " without progress (gaps between frames counted as at most " + describe_duration(max_counted_frame_gap_ns) +
            "); " + script.wait_frames.describe() +
            " (for `snapshot`: is a camera rendering to the window or offscreen image?)";
        fail_script(world, script, script.last_line_number(), message);
        // The script is over but the app may live on (a browser page): nobody waits for the stuck work any more, so
        // later commands must neither wait for it nor find time still paused.
        pending.abandon();
        virtual_time.resume();
    }
}

void fail_running_script(World& world, std::string_view message) {
    auto* script = world.try_resource<CommandScript>();
    if (script == nullptr || script->failure()) {
        return;
    }
    fail_script(world, *script, script->last_line_number(), message);
}

std::optional<ScriptProgress> script_progress(World& world) {
    const CommandScript* script = world.try_resource<CommandScript>();
    if (script == nullptr) {
        return std::nullopt;
    }
    const PendingCommandWork* pending = world.try_resource<PendingCommandWork>();
    return script->progress(pending != nullptr && pending->is_busy());
}

void install_command_script(engine_api::App& app, CommandScript script) {
    app.world().init_resource<PendingCommandWork>();
    app.world().insert_resource(std::move(script));
    app.add_system(engine_api::Schedule::FixedUpdate,
                   engine_api::system_desc(std::string(command_script_run_system), &run_next_script_line, {}, {},
                                           {std::string(command_script_set)}));
    app.add_system(engine_api::Schedule::Last,
                   engine_api::system_desc(std::string(command_script_hold_system), &hold_time_while_script_waits));
}

}  // namespace retreat::engine_core
