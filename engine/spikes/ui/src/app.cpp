#include "app.hpp"

#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <print>

namespace retreat_spike_ui {
namespace {

using retreat_spike_render::TextureFormat;
using retreat_spike_render::TextureUsage;

constexpr std::array<float, 4> clear{0.13F, 0.17F, 0.22F, 1.0F};  // stands in for the 3D scene
constexpr std::array<const char*, 4> layers{"panels", "hud", "grids", "overlay"};

std::string read_text(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string escape(const std::string& text) {
    std::string out;
    for (const char character : text) {
        if (character == '<') {
            out += "&lt;";
        } else if (character == '>') {
            out += "&gt;";
        } else if (character == '&') {
            out += "&amp;";
        } else {
            out += character;
        }
    }
    return out;
}

std::string style_of(const UiElement& element) {
    return "left: " + std::to_string(element.rect.left) + "px; top: " + std::to_string(element.rect.top) +
           "px; width: " + std::to_string(element.rect.width) + "px; height: " + std::to_string(element.rect.height) +
           "px; " + element.style;
}

Rml::Input::KeyIdentifier key_identifier(SDL_Keycode key) {
    using namespace Rml::Input;
    if (key >= SDLK_A && key <= SDLK_Z) {
        return static_cast<KeyIdentifier>(KI_A + static_cast<int>(key - SDLK_A));
    }
    if (key >= SDLK_0 && key <= SDLK_9) {
        return static_cast<KeyIdentifier>(KI_0 + static_cast<int>(key - SDLK_0));
    }
    switch (key) {
        case SDLK_RETURN:
            return KI_RETURN;
        case SDLK_BACKSPACE:
            return KI_BACK;
        case SDLK_DELETE:
            return KI_DELETE;
        case SDLK_ESCAPE:
            return KI_ESCAPE;
        case SDLK_TAB:
            return KI_TAB;
        case SDLK_SPACE:
            return KI_SPACE;
        case SDLK_LEFT:
            return KI_LEFT;
        case SDLK_RIGHT:
            return KI_RIGHT;
        case SDLK_UP:
            return KI_UP;
        case SDLK_DOWN:
            return KI_DOWN;
        case SDLK_HOME:
            return KI_HOME;
        case SDLK_END:
            return KI_END;
        default:
            return KI_UNKNOWN;
    }
}

int key_modifiers(SDL_Keymod mod) {
    using namespace Rml::Input;
    int out = 0;
    out |= (mod & SDL_KMOD_CTRL) != 0 ? KM_CTRL : 0;
    out |= (mod & SDL_KMOD_SHIFT) != 0 ? KM_SHIFT : 0;
    out |= (mod & SDL_KMOD_ALT) != 0 ? KM_ALT : 0;
    return out;
}

CommandResult need(const CommandArgs& args, std::size_t count, const char* usage) {
    if (args.size() != count) {
        return std::unexpected(std::string{"usage: "} + usage);
    }
    return {};
}

}  // namespace

bool App::System::LogMessage(Rml::Log::Type type, const Rml::String& message) {
    if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_WARNING || type == Rml::Log::LT_ASSERT) {
        std::println(stderr, "rmlui: {}", message);
        if (first_problem.empty()) {
            first_problem = message;
        }
    }
    return true;
}

void App::Listener::ProcessEvent(Rml::Event& event) {
    Rml::Element* target = event.GetTargetElement();
    if (event.GetId() == Rml::EventId::Click) {
        for (Rml::Element const* element = target; element != nullptr; element = element->GetParentNode()) {
            const auto found = app_.live_.find(element->GetId());
            if (found != app_.live_.end() && !found->second.shown.command.empty()) {
                app_.queue(found->second.shown.command);
                return;
            }
        }
        return;
    }
    // Enter in a field.
    if (event.GetParameter<int>("key_identifier", 0) != Rml::Input::KI_RETURN) {
        return;
    }
    const auto found = app_.live_.find(target->GetId());
    if (found != app_.live_.end() && !found->second.shown.field.empty()) {
        if (const auto result = app_.submit_field(found->second.shown.panel, found->second.shown.field); !result) {
            Rml::Log::Message(Rml::Log::LT_WARNING, "%s", result.error().c_str());
        }
        target->Blur();  // the keys move the character again
    }
}

App::App(retreat_spike_render::GpuDevice& device, const AppConfig& config)
    : listener_(*this), device_(device), renderer_(device, config.width, config.height, config.asset_root) {
    color_ = device_.create_texture({.width = config.width,
                                     .height = config.height,
                                     .format = TextureFormat::Rgba8Unorm,
                                     .usage = TextureUsage::RenderTarget},
                                    {});
    model_ = demo_model({.x = static_cast<float>(config.width), .y = static_cast<float>(config.height)});
    register_commands();
    Rml::SetSystemInterface(&system_);
    Rml::SetRenderInterface(&renderer_);
    if (!Rml::Initialise()) {
        failure_ = "Rml::Initialise failed";
        return;
    }
    for (const char* font : {"/fonts/Cinzel.ttf", "/fonts/AlegreyaSans-Medium.ttf"}) {
        if (!Rml::LoadFontFace(config.asset_root + font)) {
            failure_ = "cannot load font " + config.asset_root + font;
            return;
        }
    }
    const std::string theme = read_text(config.theme_path);
    if (theme.empty()) {
        failure_ = "cannot read " + config.theme_path;
        return;
    }
    context_ = Rml::CreateContext("main", {static_cast<int>(config.width), static_cast<int>(config.height)});
    std::string rml = "<rml><head><style>" + theme +
                      "\nbody { pointer-events: none; } div.layer { position: absolute; left: 0px; top: 0px;"
                      " width: 100%; height: 100%; pointer-events: none; }"
                      " button, input, div.frame { pointer-events: auto; }</style></head><body>";
    for (const char* layer : layers) {
        rml += std::string{R"(<div class="layer" id=")"} + layer + "\"></div>";
    }
    rml += "</body></rml>";
    document_ = context_ == nullptr ? nullptr : context_->LoadDocumentFromMemory(rml);
    if (document_ == nullptr) {
        failure_ = "the UI document did not load";
        return;
    }
    document_->AddEventListener(Rml::EventId::Click, &listener_);
    // Captured: the text widget stops the key from bubbling.
    document_->AddEventListener(Rml::EventId::Keydown, &listener_, true);
    document_->Show();
}

App::~App() {
    Rml::Shutdown();  // releases geometry and textures through renderer_, which outlives it
}

void App::queue(const std::string& line) {
    pending_.push_back(line);
}

void App::mirror_fields() {
    for (const auto& [id, live] : live_) {
        if (!live.shown.field.empty()) {
            const auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(live.element);
            model_.field_texts[live.shown.panel + "/" + live.shown.field] = control->GetValue();
        }
    }
}

void App::sync() {
    scene_ = build_scene(model_);
    for (auto& [id, live] : live_) {
        live.used = false;
    }
    for (const UiElement& wanted : scene_.elements) {
        auto found = live_.find(wanted.id);
        if (found == live_.end()) {
            Rml::ElementPtr created = document_->CreateElement(wanted.tag);
            created->SetId(wanted.id);
            if (wanted.tag == "input") {
                created->SetAttribute("type", "text");
                created->SetAttribute("maxlength", wanted.max_chars);
            }
            Rml::Element* element = document_->GetElementById(wanted.layer)->AppendChild(std::move(created));
            found = live_.emplace(wanted.id, Live{.element = element, .shown = {}, .used = false}).first;
        }
        Live& live = found->second;
        if (live.shown.classes != wanted.classes) {
            live.element->SetClassNames(wanted.classes);
        }
        if (live.shown.text != wanted.text) {
            live.element->SetInnerRML(escape(wanted.text));
        }
        const std::string style = style_of(wanted);
        if (live.shown.layer.empty() || style_of(live.shown) != style) {
            live.element->SetAttribute("style", style);
        }
        live.shown = wanted;
        live.used = true;
    }
    for (auto entry = live_.begin(); entry != live_.end();) {
        if (!entry->second.used) {
            entry->second.element->GetParentNode()->RemoveChild(entry->second.element);
            entry = live_.erase(entry);
        } else {
            ++entry;
        }
    }
}

void App::frame() {
    std::vector<std::string> lines;
    lines.swap(pending_);
    for (const std::string& line : lines) {
        dispatched_.push_back(line);
        std::println("dispatch: {}", line);
        if (const CommandResult result = commands_.run(line); !result) {
            std::println(stderr, "{}: {}", line, result.error());
        }
    }
    mirror_fields();
    sync();
    context_->Update();
    renderer_.begin_frame();
    context_->Render();
    renderer_.end_frame(color_, clear);
    ++system_.frame;
}

void App::pointer(float x, float y) {
    drag_move(model_, {.x = x, .y = y});
    context_->ProcessMouseMove(static_cast<int>(x), static_cast<int>(y), key_modifiers(SDL_GetModState()));
}

void App::handle_event(const SDL_Event& event) {
    switch (event.type) {
        case SDL_EVENT_MOUSE_MOTION:
            pointer(event.motion.x, event.motion.y);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            pointer(event.button.x, event.button.y);
            if (event.button.button == SDL_BUTTON_LEFT) {
                drag_press(model_, {.x = event.button.x, .y = event.button.y});
                context_->ProcessMouseButtonDown(0, 0);
            } else if (event.button.button == SDL_BUTTON_RIGHT) {
                drag_rotate(model_);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            pointer(event.button.x, event.button.y);
            if (event.button.button == SDL_BUTTON_LEFT) {
                if (const auto line = drag_release(model_)) {
                    queue(*line);
                }
                context_->ProcessMouseButtonUp(0, 0);
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            if (model_.drag && event.key.key == SDLK_R) {
                drag_rotate(model_);
            } else if (model_.drag && event.key.key == SDLK_ESCAPE) {
                drag_cancel(model_);
            } else {
                context_->ProcessKeyDown(key_identifier(event.key.key), key_modifiers(event.key.mod));
            }
            break;
        case SDL_EVENT_KEY_UP:
            context_->ProcessKeyUp(key_identifier(event.key.key), key_modifiers(event.key.mod));
            break;
        case SDL_EVENT_TEXT_INPUT:
            context_->ProcessTextInput(Rml::String(event.text.text));
            break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            context_->ProcessMouseLeave();
            break;
        default:
            break;
    }
}

Rml::Element* App::field_element(const std::string& panel, const std::string& field) {
    const auto found = live_.find("field-" + panel + "-" + field);
    return found == live_.end() ? nullptr : found->second.element;
}

CommandResult App::submit_field(const std::string& panel, const std::string& field) {
    Rml::Element* element = field_element(panel, field);
    const auto owner = std::ranges::find(model_.panels, panel, &Panel::id);
    if (element == nullptr || owner == model_.panels.end()) {
        return std::unexpected("no shown field " + panel + "/" + field);
    }
    const auto spec = std::ranges::find(owner->fields, field, &TextField::id);
    auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(element);
    const std::string text = control->GetValue();
    if (text.find_first_not_of(' ') == std::string::npos) {
        if (!spec->empty_submit_line.empty()) {
            queue(spec->empty_submit_line);
        }
        return {};
    }
    queue(spec->submit_command + " " + quote_word(text));
    if (spec->clear_on_submit) {
        control->SetValue("");
    }
    return {};
}

CommandResult App::run_line(const std::string& line) {
    return commands_.run(line);
}

void App::register_commands() {
    const auto add = [this](const char* id, CommandHandler handler) { commands_.add(id, std::move(handler)); };

    // Stub game commands: what a click or a drop runs.
    add("game.use", [](const CommandArgs&) -> CommandResult { return {}; });
    add("game.say", [](const CommandArgs&) -> CommandResult { return {}; });
    add("grid.move", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 5, "grid.move <grid> <item> <x> <y> <0|1>"); !ok) {
            return ok;
        }
        for (GridView& source : model_.grids) {
            const auto item = std::ranges::find(source.items, args[1], &GridItem::id);
            if (item == source.items.end()) {
                continue;
            }
            const auto target = std::ranges::find(model_.grids, args[0], &GridView::id);
            if (target == model_.grids.end()) {
                break;
            }
            GridItem moved = *item;
            moved.x = std::stoi(args[2]);
            moved.y = std::stoi(args[3]);
            moved.rotated = args[4] == "1";
            if (!fits_at(*target, &*target == &source ? moved.id : std::string{}, moved.drawn_size(),
                         {.x = moved.x, .y = moved.y})) {
                return std::unexpected("no room for " + moved.id);
            }
            source.items.erase(item);
            target->items.push_back(moved);
            return {};
        }
        return std::unexpected("no item " + args[1] + " or window " + args[0]);
    });

    const auto show = [this](const CommandArgs& args, bool visible) -> CommandResult {
        const auto panel =
            args.size() == 1 ? std::ranges::find(model_.panels, args[0], &Panel::id) : model_.panels.end();
        if (panel == model_.panels.end()) {
            return std::unexpected("usage: ui.show_panel|hide_panel <panel>");
        }
        panel->visible = visible;
        return {};
    };
    add("ui.show_panel", [show](const CommandArgs& args) { return show(args, true); });
    add("ui.hide_panel", [show](const CommandArgs& args) { return show(args, false); });
    add("ui.show_grids", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 1, "ui.show_grids <on|off>"); !ok) {
            return ok;
        }
        if ((args[0] == "off" && !model_.grids.empty()) || (args[0] == "on" && model_.grids.empty())) {
            hidden_grids_.swap(model_.grids);
        }
        return {};
    });
    add("ui.press", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 2, "ui.press <panel> <entry>"); !ok) {
            return ok;
        }
        const auto found = live_.find("button-" + args[0] + "-" + args[1]);
        if (found == live_.end()) {
            return std::unexpected("button " + args[0] + "/" + args[1] + " is not shown");
        }
        queue(found->second.shown.command);
        return {};
    });
    add("ui.focus_field", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 2, "ui.focus_field <panel> <field>"); !ok) {
            return ok;
        }
        Rml::Element* element = field_element(args[0], args[1]);
        if (element == nullptr || !element->Focus()) {
            return std::unexpected("no shown field " + args[0] + "/" + args[1]);
        }
        return {};
    });
    add("ui.type_text", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 1, "ui.type_text <text>"); !ok) {
            return ok;
        }
        const Rml::Element* focus = context_->GetFocusElement();
        if (focus == nullptr || focus->GetTagName() != "input") {
            return std::unexpected("no field has the focus");
        }
        context_->ProcessTextInput(Rml::String(args[0]));
        return {};
    });
    add("ui.submit_field", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 2, "ui.submit_field <panel> <field>"); !ok) {
            return ok;
        }
        return submit_field(args[0], args[1]);
    });

    add("ui.drag_start", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 2, "ui.drag_start <grid> <item>"); !ok) {
            return ok;
        }
        const auto point = item_point(model_, args[0], args[1], {.x = 0, .y = 0});
        if (!point) {
            return std::unexpected("no item " + args[1] + " in " + args[0]);
        }
        drag_press(model_, *point);
        return {};
    });
    add("ui.drag_over", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 3, "ui.drag_over <grid> <x> <y>"); !ok) {
            return ok;
        }
        const GridWindow* window = scene_.grids.window(args[0]);
        if (!model_.drag || window == nullptr) {
            return std::unexpected("nothing is dragged, or no window " + args[0]);
        }
        const float cell = scene_.grids.cell;
        drag_move(model_, {.x = window->cells.left + (std::stof(args[1]) + 0.5F) * cell,
                           .y = window->cells.top + (std::stof(args[2]) + 0.5F) * cell});
        return {};
    });
    add("ui.drag_rotate", [this](const CommandArgs&) -> CommandResult {
        drag_rotate(model_);
        return {};
    });
    add("ui.drag_drop", [this](const CommandArgs&) -> CommandResult {
        if (const auto line = drag_release(model_)) {
            queue(*line);
        }
        return {};
    });
    add("ui.drag_cancel", [this](const CommandArgs&) -> CommandResult {
        drag_cancel(model_);
        return {};
    });
    add("ui.hover_item", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 2, "ui.hover_item <grid> <item>"); !ok) {
            return ok;
        }
        model_.hover = Hover{.grid = args[0], .item = args[1]};
        return {};
    });

    // Real input, through the same translation as SDL's events (`handle_event`).
    const auto mouse = [this](Uint32 type, Vec2 at, Uint8 button) {
        SDL_Event event{};
        event.type = type;
        if (type == SDL_EVENT_MOUSE_MOTION) {
            event.motion.x = at.x;
            event.motion.y = at.y;
        } else {
            event.button.x = at.x;
            event.button.y = at.y;
            event.button.button = button;
        }
        handle_event(event);
    };
    add("input.pointer_move", [mouse](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 2, "input.pointer_move <x> <y>"); !ok) {
            return ok;
        }
        mouse(SDL_EVENT_MOUSE_MOTION, {.x = std::stof(args[0]), .y = std::stof(args[1])}, 0);
        return {};
    });
    add("input.pointer_move_to", [this, mouse](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 1, "input.pointer_move_to <element id>"); !ok) {
            return ok;
        }
        const auto found = live_.find(args[0]);
        if (found == live_.end()) {
            return std::unexpected("no element " + args[0]);
        }
        const Rect rect = found->second.shown.rect;
        mouse(SDL_EVENT_MOUSE_MOTION, {.x = rect.left + rect.width / 2.0F, .y = rect.top + rect.height / 2.0F}, 0);
        return {};
    });
    const auto button = [this, mouse](const CommandArgs& args, Uint32 type) -> CommandResult {
        const bool right = !args.empty() && args[0] == "right";
        mouse(type, model_.pointer, right ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT);
        return {};
    };
    add("input.pointer_press", [button](const CommandArgs& args) { return button(args, SDL_EVENT_MOUSE_BUTTON_DOWN); });
    add("input.pointer_release", [button](const CommandArgs& args) { return button(args, SDL_EVENT_MOUSE_BUTTON_UP); });
    add("input.type_keys", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 1, "input.type_keys <text>"); !ok) {
            return ok;
        }
        SDL_Event event{};
        event.type = SDL_EVENT_TEXT_INPUT;
        event.text.text = args[0].c_str();
        handle_event(event);
        return {};
    });
    add("input.press_key", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 1, "input.press_key <SDL key name>"); !ok) {
            return ok;
        }
        const SDL_Keycode key = SDL_GetKeyFromName(args[0].c_str());
        if (key == SDLK_UNKNOWN) {
            return std::unexpected("unknown key " + args[0]);
        }
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = key;
        handle_event(event);
        event.type = SDL_EVENT_KEY_UP;
        handle_event(event);
        return {};
    });

    add("assert.ui_field", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 3, "assert.ui_field <panel> <field> <text>"); !ok) {
            return ok;
        }
        const std::string text = model_.field_texts[args[0] + "/" + args[1]];
        return text == args[2] ? CommandResult{} : std::unexpected("field holds `" + text + "`");
    });
    add("assert.ui_focused", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 2, "assert.ui_focused <panel> <field>"); !ok) {
            return ok;
        }
        const Rml::Element* focus = context_->GetFocusElement();
        return focus != nullptr && focus == field_element(args[0], args[1])
                   ? CommandResult{}
                   : std::unexpected("it does not have the focus");
    });
    add("assert.dispatched", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 1, "assert.dispatched \"<command line>\""); !ok) {
            return ok;
        }
        const bool found = std::ranges::find(dispatched_, args[0]) != dispatched_.end();
        std::string all;
        for (const std::string& line : dispatched_) {
            all += " [" + line + "]";
        }
        return found ? CommandResult{} : std::unexpected("dispatched:" + all);
    });
    add("assert.grid_item", [this](const CommandArgs& args) -> CommandResult {
        if (auto ok = need(args, 5, "assert.grid_item <grid> <item> <x> <y> <0|1>"); !ok) {
            return ok;
        }
        const auto view = std::ranges::find(model_.grids, args[0], &GridView::id);
        const GridItem* item = view == model_.grids.end() ? nullptr : view->item(args[1]);
        if (item == nullptr) {
            return std::unexpected("no item " + args[1] + " in " + args[0]);
        }
        const bool same =
            item->x == std::stoi(args[2]) && item->y == std::stoi(args[3]) && item->rotated == (args[4] == "1");
        return same ? CommandResult{}
                    : std::unexpected("it is at " + std::to_string(item->x) + " " + std::to_string(item->y) +
                                      (item->rotated ? " 1" : " 0"));
    });
}

}  // namespace retreat_spike_ui
