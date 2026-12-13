// The UI's install, systems and asset reader.
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <variant>

#include "retreat_engine_api/command_registry.hpp"
#include "retreat_engine_api/error.hpp"
#include "retreat_engine_api/input_actions.hpp"
#include "retreat_engine_api/ui_hud.hpp"
#include "retreat_engine_api/ui_panel.hpp"
#include "retreat_engine_core/command_dispatch.hpp"
#include "retreat_engine_core/command_script.hpp"
#include "retreat_engine_core/engine_log.hpp"
#include "retreat_engine_core/pending_work.hpp"
#include "retreat_engine_input/input.hpp"
#include "retreat_engine_ui/ui.hpp"
#include "state.hpp"

namespace retreat::engine_ui {
namespace {

using engine_api::World;

void check_declarations(World& world) {
    const auto& panels = world.resource<const engine_api::UiPanels>();
    const auto& commands = world.resource<const engine_api::CommandRegistry>();
    const auto unknown =
        panels.entries_with_unknown_commands([&commands](std::string_view id) { return commands.contains(id); });
    if (!unknown.empty()) {
        throw engine_api::FatalError(
            std::format("UI panel entry `{}` runs command `{}`, which no plugin registered; register it "
                        "or fix the entry's command line",
                        unknown.front().first, unknown.front().second));
    }
    if (const auto* actions = world.try_resource<engine_api::InputActions>()) {
        for (const std::string& label : panels.labels()) {
            for (const std::string& id : engine_api::key_label_actions(label)) {
                if (actions->contains(id)) {
                    continue;
                }
                std::string ids;
                for (const std::string& known : actions->ids()) {
                    ids += (ids.empty() ? "" : ", ") + known;
                }
                throw engine_api::FatalError(
                    std::format("UI label `{}` names the input action `{}`, which no plugin registered; "
                                "fix the `{{key:..}}` name or register the action. Actions: {}",
                                label, id, ids));
            }
        }
    }
    const auto problems = world.resource<const engine_api::UiTheme>().problems();
    if (!problems.empty()) {
        throw engine_api::FatalError("UiTheme: " + problems.front());
    }
}

// The frame's pointer events go to RmlUi, and input learns whether the pointer is on a button.
void pointer_system(World& world) {
    auto& state = world.resource<UiState>();
    if (state.runtime == nullptr) {
        return;
    }
    UiRuntime& runtime = *state.runtime;
    for (const engine_input::InputEvent& event : world.resource<const engine_input::InputState>().events) {
        if (const auto* move = std::get_if<engine_input::PointerMoveEvent>(&event)) {
            runtime.pointer_move(move->x, move->y);
        } else if (const auto* key = std::get_if<engine_input::KeyEvent>(&event)) {
            if (key->key == engine_api::InputKey::MouseLeft && !key->repeat) {
                runtime.pointer_button(key->down);
            }
        } else if (std::holds_alternative<engine_input::FocusLostEvent>(event)) {
            runtime.pointer_leave();
        }
    }
    for (auto& click : runtime.take_clicks()) {
        state.presses.push_back(std::move(click));
    }
    world.resource<engine_input::InputGate>().pointer_over_ui = runtime.pointer_over_ui();
}

// Runs the pressed buttons' command lines: here, because a command cannot run another one.
void run_presses(World& world) {
    const auto presses = std::exchange(world.resource<UiState>().presses, {});
    for (const auto& [panel, entry] : presses) {
        const auto found = world.resource<const engine_api::UiPanels>().entry(panel, entry);
        if (!found) {
            continue;
        }
        const bool drawn = world.resource<const UiState>().runtime != nullptr;
        const std::string source =
            std::format("button `{}` of panel `{}`{}", entry, panel, drawn ? "" : " (not drawn)");
        engine_core::dispatch_command_line(world, source, found->command_line);
    }
}

void apply_theme(World& world, UiState& state) {
    const auto& theme = world.resource<const engine_api::UiTheme>();
    if (state.applied == theme || state.refused == theme) {
        return;
    }
    const auto applied = state.runtime->apply_theme(theme);
    if (applied) {
        state.applied = theme;
        state.refused.reset();
    } else {
        state.refused = theme;
        state.theme_error = applied.error();
        engine_core::log_error(world, state.theme_error);
        engine_core::fail_running_script(world, state.theme_error);
    }
    auto& pending = world.resource<engine_core::PendingCommandWork>();
    for (; state.theme_waits > 0; --state.theme_waits) {
        if (applied) {
            pending.finish();
        } else {
            pending.fail(state.theme_error);
        }
    }
}

void sync_system(World& world) {
    auto& state = world.resource<UiState>();
    if (state.runtime == nullptr) {
        return;
    }
    apply_theme(world, state);
    const auto* actions = world.try_resource<engine_api::InputActions>();
    const auto* capture = world.try_resource<engine_api::KeyCapture>();
    const ViewNode view = build_view({.panels = world.resource<const engine_api::UiPanels>(),
                                      .hud = world.resource<const engine_api::UiHud>(),
                                      .theme = world.resource<const engine_api::UiTheme>(),
                                      .viewport = {static_cast<float>(state.width), static_cast<float>(state.height)},
                                      .label = [actions, capture](const std::string& text) {
                                          return actions != nullptr && capture != nullptr
                                                     ? engine_api::expand_key_labels(text, *actions, *capture)
                                                     : text;
                                      }});
    state.runtime->sync(view, state.width, state.height);
    for (const std::string& message : state.runtime->take_messages()) {
        engine_core::log_error(world, "rmlui: " + message);
    }
}

void install_once(engine_api::App& app, UiSetup setup) {
    World& world = app.world();
    world.init_resource<engine_api::UiPanels>();
    world.init_resource<engine_api::UiTextFields>();
    world.init_resource<engine_api::UiHud>();
    world.init_resource<engine_api::UiTheme>();
    world.init_resource<UiAssetFolder>();
    if (!setup.assets) {
        setup.assets = [&world](std::string_view path) {
            return folder_asset_reader(world.resource<const UiAssetFolder>().path)(path);
        };
    }
    UiState state;
    state.width = setup.width;
    state.height = setup.height;
    if (setup.device != nullptr) {
        state.runtime = std::make_unique<UiRuntime>(*setup.device, std::move(setup.assets));
    }
    world.insert_resource(std::move(state));
    register_ui_commands(app);
    engine_api::register_action(
        app, {.id = "ui_toggle_debug", .command_line = "ui.toggle_debug", .default_keys = {engine_api::InputKey::F1}});
    app.add_system(engine_api::Schedule::Startup,
                   engine_api::system_desc("ui.check_declarations", &check_declarations));
    app.add_system(
        engine_api::Schedule::PreUpdate,
        engine_api::system_desc("ui.pointer", &pointer_system, {}, {}, {std::string(engine_input::input_ui_gate_set)}));
    app.add_system(engine_api::Schedule::Update, engine_api::system_desc("ui.run_presses", &run_presses));
    app.add_system(engine_api::Schedule::PostUpdate,
                   engine_api::system_desc("ui.sync", &sync_system, {}, setup.draw_systems));
}

}  // namespace

AssetReader folder_asset_reader(std::string folder) {
    return
        [folder = std::move(folder)](std::string_view path) -> std::expected<std::vector<std::uint8_t>, std::string> {
            const std::filesystem::path relative(path);
            bool leaves = relative.is_absolute() || relative.has_root_path();
            for (const auto& part : relative) {
                leaves = leaves || part == "..";
            }
            if (leaves) {
                return std::unexpected("asset paths are relative and stay inside the assets folder");
            }
            const std::filesystem::path full = std::filesystem::path(folder) / relative;
            std::ifstream in(full, std::ios::binary);
            if (!in) {
                return std::unexpected("cannot open " + full.generic_string());
            }
            return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        };
}

void install_ui(engine_api::App& app, UiSetup setup) {
    app.install("engine.ui", &install_once, std::move(setup));
}

void set_ui_viewport(engine_api::World& world, std::uint32_t width, std::uint32_t height) {
    if (auto* state = world.try_resource<UiState>(); state != nullptr && width > 0 && height > 0) {
        state->width = width;
        state->height = height;
    }
}

void draw_ui(engine_api::World& world, engine_render::Renderer& renderer) {
    if (auto* state = world.try_resource<UiState>(); state != nullptr && state->runtime != nullptr) {
        state->runtime->draw(renderer);
    }
}

}  // namespace retreat::engine_ui
