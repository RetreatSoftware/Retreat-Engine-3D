// Bot clients (native only; port of `platform/native_bots.rs`): `--bots <count> --connect <url> --commands <script>`
// runs `count` clients of one server in one process (`--bot-first <n>` numbers them from n, default 1).
//
// Each bot is a real client: its own Host with the game's plugins (what a player's process builds, without a window or
// a GPU), its own connection and its own thread. Its script is the `--commands` file with every `{bot}` replaced by
// its number; errors name `<file>#bot<number>:<line>`, and every log line it echoes starts `bot{n=<number>}: `. Its
// seed is the launch seed plus its number. It does not predict (ClientConfig::takes_server_values) and runs in real
// time. When every script has ended the process prints `retreat-bots: <passed> of <count> bots passed` and exits 0,
// or 1 when any failed; the first failure stops the others.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "host.hpp"
#include "retreat_engine_core/launch_options.hpp"
#include "retreat_engine_platform/platform.hpp"

namespace retreat::engine_platform {

inline constexpr std::string_view bot_number_placeholder = "{bot}";

// The script of bot `number`: `script_template` with every placeholder replaced.
[[nodiscard]] std::string bot_script_text(std::string_view script_template, std::uint32_t number);

// A bot's asset source (called on the bot's thread; null for none).
using MakeBotAssets = std::function<std::unique_ptr<engine_core::AssetSource>()>;

// Runs the bots of `options.bots` with the script `script` (not yet filled in) and returns the exit code.
[[nodiscard]] int run_bots(const engine_core::LaunchOptions& options, const ScriptSource& script,
                           AddGamePlugins add_game_plugins, const MakeBotAssets& make_assets);

}  // namespace retreat::engine_platform
