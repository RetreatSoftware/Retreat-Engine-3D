// The UI's install and systems.
#include <algorithm>
#include <format>
#include <variant>

#include "retreat_engine_api/art_zones.hpp"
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
#include "view_parts.hpp"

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

// The frame's pointer events go to RmlUi (hover and button clicks).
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

// The bytes of a finished load.
std::expected<std::vector<std::uint8_t>, std::string> bytes_of(const UiFileLoads& loads, std::string_view path) {
    const auto found = loads.find(path);
    if (found == loads.end() || !found->second->result) {
        return std::unexpected(std::string("the file was not read"));
    }
    const auto& result = *found->second->result;
    if (!result) {
        return std::unexpected(result.error().message);
    }
    std::vector<std::uint8_t> out(result->size());
    std::ranges::transform(*result, out.begin(), [](std::byte byte) { return std::to_integer<std::uint8_t>(byte); });
    return out;
}

// Reads the theme's files and, once all are there, puts the theme on screen. While they are on their way the script
// is held, so a snapshot never shows the old look.
void apply_theme(World& world, UiState& state) {
    const auto& theme = world.resource<const engine_api::UiTheme>();
    auto& pending = world.resource<engine_core::PendingCommandWork>();
    // A hold the script gave up on (timeout) is not finished again.
    const auto release_hold = [&state, &pending] {
        if (state.load_hold == pending.epoch()) {
            pending.finish();
        }
        state.load_hold.reset();
    };
    if (state.applied == theme || state.refused == theme) {
        // Back to a theme already decided while another was loading: drop that load.
        state.loading.reset();
        state.theme_files.clear();
        release_hold();
        return;
    }
    if (state.loading != theme) {
        state.loading = theme;
        state.theme_files = load_theme_files(world, theme);
        state.files_seen = 0;
    }
    const std::size_t finished = finished_count(state.theme_files);
    if (finished < state.theme_files.size()) {
        if (!state.load_hold) {
            pending.start();
            state.load_hold = pending.epoch();
        } else if (finished > state.files_seen) {
            pending.note_progress();
        }
        state.files_seen = finished;
        return;
    }
    const auto applied = state.runtime->apply_theme(
        theme, [&state](std::string_view path) { return bytes_of(state.theme_files, path); });
    state.loading.reset();
    state.theme_files.clear();
    if (applied) {
        state.applied = theme;
        state.refused.reset();
    } else {
        state.refused = theme;
        state.theme_error = applied.error();
        engine_core::log_error(world, state.theme_error);
        engine_core::fail_running_script(world, state.theme_error);
    }
    release_hold();
    for (; state.theme_waits > 0; --state.theme_waits) {
        if (applied) {
            pending.finish();
        } else {
            pending.fail(state.theme_error);
        }
    }
}

// Starts reading the icons the windows name and puts the arrived ones on screen.
void load_icons(World& world, UiState& state) {
    for (const engine_api::GridViewRef& ref : world.resource<const engine_api::UiGrids>().views()) {
        for (const engine_api::UiGridItem& item : ref.view->items) {
            if (item.image && !state.icons.contains(*item.image) && !state.icon_errors.contains(*item.image) &&
                !state.icon_loads.contains(*item.image)) {
                state.icon_loads.emplace(*item.image, load_ui_file(world, *item.image, UiFileKind::Image));
            }
        }
    }
    std::erase_if(state.icon_loads, [&](const auto& entry) {
        const auto& [path, load] = entry;
        if (!load->result) {
            return false;
        }
        const auto bytes = bytes_of(state.icon_loads, path);
        const auto added = bytes ? state.runtime->add_icon(path, *bytes) : std::unexpected(bytes.error());
        if (added) {
            state.icons.insert(path);
        } else {
            state.icon_errors.emplace(path, added.error());
            engine_core::log_error(world, std::format("grid item icon `{}`: {}", path, added.error()));
        }
        return true;
    });
}

void sync_system(World& world) {
    auto& state = world.resource<UiState>();
    if (state.runtime == nullptr) {
        return;
    }
    apply_theme(world, state);
    load_icons(world, state);
    const engine_api::GridLayout grids = grid_layout(world);
    const auto* actions = world.try_resource<engine_api::InputActions>();
    const auto* capture = world.try_resource<engine_api::KeyCapture>();
    const ViewNode view = build_view({.panels = world.resource<const engine_api::UiPanels>(),
                                      .hud = world.resource<const engine_api::UiHud>(),
                                      .theme = world.resource<const engine_api::UiTheme>(),
                                      .fields = world.resource<const engine_api::UiTextFields>(),
                                      .caret = state.caret,
                                      .draw_caret = !state.page_fields,
                                      .grids = world.resource<const engine_api::UiGrids>(),
                                      .grid_layout = grids,
                                      .pointer = state.pointer,
                                      .icons = state.icons,
                                      .viewport = {static_cast<float>(state.width), static_cast<float>(state.height)},
                                      .label =
                                          [actions, capture](const std::string& text) {
                                              return actions != nullptr && capture != nullptr
                                                         ? engine_api::expand_key_labels(text, *actions, *capture)
                                                         : text;
                                          },
                                      .art_loading = world.has_resource<engine_api::ArtLoadingHold>()});
    // Hidden: an empty root, so nothing is drawn or clicked; the model is untouched.
    state.runtime->sync(state.hidden ? parts::element("root", "", "") : view, state.width, state.height);
    for (const std::string& message : state.runtime->take_messages()) {
        engine_core::log_error(world, "rmlui: " + message);
    }
}

void install_once(engine_api::App& app, const UiSetup& setup) {
    World& world = app.world();
    world.init_resource<engine_api::UiPanels>();
    world.init_resource<engine_api::UiTextFields>();
    world.init_resource<engine_api::UiHud>();
    world.init_resource<engine_api::UiTheme>();
    world.init_resource<engine_core::Assets>();
    UiState state;
    state.width = setup.width;
    state.height = setup.height;
    if (setup.device != nullptr) {
        state.runtime = std::make_unique<UiRuntime>(*setup.device);
    }
    world.insert_resource(std::move(state));
    engine_api::add_ui_grid_contract(app);
    register_ui_commands(app);
    install_text_fields(app);
    install_grid_commands(app);
    install_extra_commands(app);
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

engine_api::GridLayout grid_layout(engine_api::World& world) {
    const auto& state = world.resource<const UiState>();
    const engine_api::UiVec2 viewport{static_cast<float>(state.width), static_cast<float>(state.height)};
    const auto& panels = world.resource<const engine_api::UiPanels>();
    const auto& hud = world.resource<const engine_api::UiHud>();
    const std::vector<const engine_api::HudState*> widgets = hud.widgets();
    return engine_api::compute_grid_layout(world.resource<const engine_api::UiGrids>().views(), viewport,
                                           engine_api::top_area_bottom(panels, widgets, viewport),
                                           engine_api::bottom_area_height(panels, widgets, viewport));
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
