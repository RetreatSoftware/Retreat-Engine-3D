// The spike's UI application (task U): RmlUi on UiRenderer, one RmlUi element per UiElement, SDL
// events translated to RmlUi (the one place), a stub command registry and the demo state.
#pragma once

#include <RmlUi/Core.h>
#include <SDL3/SDL_events.h>

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "commands.hpp"
#include "render_interface.hpp"
#include "ui_model.hpp"

namespace retreat_spike_ui {

struct AppConfig {
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::string asset_root{};  // holds fonts/ and ui/ (sandbox/assets)
    std::string theme_path{};  // theme.rcss
};

/// The demo state: two panels stacked top left, one top right, a hidden centered menu, two grid
/// windows and a HUD.
[[nodiscard]] UiModel demo_model(Vec2 viewport);

class App {
public:
    App(retreat_spike_render::GpuDevice& device, const AppConfig& config);
    App(const App&) = delete;
    App& operator=(const App&) = delete;
    App(App&&) = delete;
    App& operator=(App&&) = delete;
    ~App();

    /// Empty when RmlUi, its fonts and its document are ready.
    [[nodiscard]] const std::string& failure() const {
        return failure_;
    }

    /// Runs queued command lines, brings the RmlUi elements in line with the model and draws.
    void frame();
    /// Input, from SDL or synthesized by the `input.*` commands.
    void handle_event(const SDL_Event& event);
    /// Runs a script line now.
    [[nodiscard]] CommandResult run_line(const std::string& line);

    [[nodiscard]] retreat_spike_render::TextureId color() const {
        return color_;
    }
    [[nodiscard]] const UiModel& model() const {
        return model_;
    }
    [[nodiscard]] const UiScene& scene() const {
        return scene_;
    }
    [[nodiscard]] const FrameStats& stats() const {
        return renderer_.stats();
    }
    /// Command lines the UI dispatched (clicks, Enter, drops), in order.
    [[nodiscard]] const std::vector<std::string>& dispatched() const {
        return dispatched_;
    }

private:
    class System final : public Rml::SystemInterface {
    public:
        // Frame time, not wall time, so a caret blink is the same on every run.
        double GetElapsedTime() override {
            return static_cast<double>(frame) / 64.0;
        }
        bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;
        std::uint64_t frame = 0;
        std::string first_problem;
    };

    class Listener final : public Rml::EventListener {
    public:
        explicit Listener(App& app) : app_(app) {}
        void ProcessEvent(Rml::Event& event) override;

    private:
        App& app_;
    };

    struct Live {
        Rml::Element* element = nullptr;
        UiElement shown;
        bool used = false;
    };

    void register_commands();
    void queue(const std::string& line);
    void sync();
    void mirror_fields();
    [[nodiscard]] Rml::Element* field_element(const std::string& panel, const std::string& field);
    [[nodiscard]] CommandResult submit_field(const std::string& panel, const std::string& field);
    void pointer(float x, float y);

    System system_;
    Listener listener_;
    retreat_spike_render::GpuDevice& device_;
    UiRenderer renderer_;
    retreat_spike_render::TextureId color_;
    Rml::Context* context_ = nullptr;
    Rml::ElementDocument* document_ = nullptr;
    std::map<std::string, Live> live_;
    UiModel model_;
    std::vector<GridView> hidden_grids_;
    UiScene scene_;
    CommandRegistry commands_;
    std::vector<std::string> pending_;
    std::vector<std::string> dispatched_;
    std::string failure_;
};

}  // namespace retreat_spike_ui
