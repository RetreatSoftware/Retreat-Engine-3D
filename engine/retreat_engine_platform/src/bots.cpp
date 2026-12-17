#include "bots.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <format>
#include <print>
#include <thread>
#include <vector>

#include "retreat_engine_core/engine_log.hpp"

namespace retreat::engine_platform {
namespace {

using Clock = std::chrono::steady_clock;

// One bot until its script ends the app (or another bot failed). True when its script passed.
bool run_one_bot(engine_core::LaunchOptions options, const ScriptSource& script, std::uint32_t number,
                 AddGamePlugins add_game_plugins, const MakeBotAssets& make_assets, const std::atomic<bool>& stop) {
    options.seed += number;
    auto host = Host::create(options,
                             ScriptSource{.name = std::format("{}#bot{}", script.name, number),
                                          .text = bot_script_text(script.text, number)},
                             nullptr, false, add_game_plugins, make_assets ? make_assets() : nullptr);
    if (!host) {
        std::println(stderr, "bot{{n={}}}: {}", number, host.error());
        return false;
    }
    auto& log = (*host)->world().resource<engine_core::EngineLog>();
    log.echo_prefix = std::format("bot{{n={}}}: ", number);
    const auto wait = engine_core::LaunchOptions::headless_frame_wait(true, options.real_time);
    auto previous = Clock::now();
    bool first = true;
    while (true) {
        const auto started = Clock::now();
        const auto delta = first ? 0 : std::chrono::duration_cast<std::chrono::nanoseconds>(started - previous).count();
        first = false;
        previous = started;
        (*host)->frame(delta);
        if (const auto code = (*host)->exit_code()) {
            return *code == 0;
        }
        if (stop.load()) {
            engine_core::log_info((*host)->world(), "stopped, another bot failed");
            return false;
        }
        const auto spent = Clock::now() - started;
        if (spent < wait) {
            std::this_thread::sleep_for(wait - spent);
        }
    }
}

}  // namespace

std::string bot_script_text(std::string_view script_template, std::uint32_t number) {
    const std::string value = std::to_string(number);
    std::string text(script_template);
    for (std::size_t at = text.find(bot_number_placeholder); at != std::string::npos;
         at = text.find(bot_number_placeholder, at + value.size())) {
        text.replace(at, bot_number_placeholder.size(), value);
    }
    return text;
}

int run_bots(const engine_core::LaunchOptions& options, const ScriptSource& script, AddGamePlugins add_game_plugins,
             const MakeBotAssets& make_assets) {
    const engine_core::BotsLaunch bots = options.bots.value_or(engine_core::BotsLaunch{.count = 1, .first = 1});
    std::println("retreat-bots: starting {} bots (numbers {} to {}), script `{}`", bots.count, bots.first,
                 bots.first + bots.count - 1, script.name);
    std::fflush(stdout);
    std::atomic<bool> stop = false;
    std::atomic<std::uint32_t> passed = 0;
    {
        std::vector<std::jthread> threads;
        threads.reserve(bots.count);
        for (std::uint32_t index = 0; index < bots.count; ++index) {
            const std::uint32_t number = bots.first + index;
            threads.emplace_back([&, number] {
                bool ok = false;
                try {
                    ok = run_one_bot(options, script, number, add_game_plugins, make_assets, stop);
                } catch (const std::exception& error) {
                    std::println(stderr, "bot{{n={}}}: stopped on an internal error: {}", number, error.what());
                }
                if (ok) {
                    ++passed;
                } else {
                    stop = true;
                }
            });
        }
    }
    std::println("retreat-bots: {} of {} bots passed", passed.load(), bots.count);
    std::fflush(stdout);
    return passed.load() == bots.count ? 0 : 1;
}

}  // namespace retreat::engine_platform
