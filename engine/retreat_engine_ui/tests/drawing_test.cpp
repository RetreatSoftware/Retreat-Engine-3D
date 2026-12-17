// Drawing with RmlUi on the software adapter (native only: node has no GPU). Replaces the tests of ui_theme.rs
// (`the_default_theme_needs_no_font`, `a_themes_fonts_load_before_the_assert_passes`,
// `wait_theme_loaded_holds_the_script_until_the_fonts_are_loaded`, `wait_theme_loaded_fails_naming_a_missing_font`,
// `an_app_without_text_loads_no_font_and_needs_none`, `a_missing_font_fails_naming_it`) and of ui_panels.rs
// (`a_button_wears_its_state_art_or_else_the_normal_art`). The UI shader's GLSL compiles here too.
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "retreat_engine_api/ui_theme.hpp"
#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_ui/view.hpp"
#include "ui_app.hpp"
#include "ui_shaders_generated.hpp"

namespace retreat::engine_ui {
namespace {

engine_gpu::Pixels drawn(engine_gpu::GpuDevice& device, const std::string& script);

// One software (WARP) device for the whole run, made and warmed before the first test: creating one takes 0.3 s and
// its first draw 1 s, over the limit of one test. A test that uses it checks `error()` and leaves nothing on it.
class SoftwareDevice final : public ::testing::Environment {
public:
    void SetUp() override {
        engine_gpu::create_webgpu_device(
            {.software = true}, [this](std::unique_ptr<engine_gpu::GpuDevice> created, const std::string& why) {
                EXPECT_EQ(why, "");
                device_ = std::move(created);
            });
        if (device_ != nullptr) {
            static_cast<void>(drawn(*device_, "ui.show_panel menu\nwait 2\nquit\n"));
        }
    }
    void TearDown() override {
        device_.reset();
    }
    engine_gpu::GpuDevice* device() {
        return device_.get();
    }

private:
    std::unique_ptr<engine_gpu::GpuDevice> device_;
};

SoftwareDevice* const shared_device = [] {
    auto* environment = new SoftwareDevice;  // NOLINT(cppcoreguidelines-owning-memory): gtest owns it
    ::testing::AddGlobalTestEnvironment(environment);
    return environment;
}();

engine_gpu::GpuDevice* software_device() {
    return shared_device->device();
}

engine_api::UiTheme fonts(const char* title, const char* body) {
    engine_api::UiTheme theme;
    theme.title_font = title;
    theme.body_font = body;
    return theme;
}

// The script's failure with this theme, the sandbox's assets and a device (null: an app that draws nothing).
std::string run_with_theme(engine_gpu::GpuDevice* device, const engine_api::UiTheme& theme, const std::string& script) {
    engine_api::App app;
    testing::install_test_ui(app, script, {.device = device});
    app.world().resource<engine_core::Assets>().source =
        std::make_unique<testing::FolderSource>(RETREAT_SANDBOX_ASSETS);
    app.world().resource<engine_api::UiTheme>() = theme;
    return testing::run(app);
}

TEST(UiDrawing, themes_load_their_fonts_and_a_missing_one_fails_naming_it) {
    const auto device = software_device();
    ASSERT_NE(device, nullptr);
    const auto demo = fonts("fonts/Cinzel.ttf", "fonts/AlegreyaSans-Medium.ttf");
    EXPECT_EQ(run_with_theme(device, {}, "wait 1\nassert.ui_fonts_loaded\nquit\n"), "");
    EXPECT_EQ(run_with_theme(device, demo, "ui.wait_theme_loaded\nassert.ui_fonts_loaded\nquit\n"), "");
    const std::string failure =
        run_with_theme(device, fonts("", "fonts/Nowhere.ttf"), "wait 1\nui.wait_theme_loaded\nquit\n");
    EXPECT_NE(failure.find("fonts/Nowhere.ttf"), std::string::npos) << failure;
    EXPECT_EQ(device->error(), "");
}

struct LateFiles {
    testing::FolderSource* source = nullptr;  // owned by engine_core::Assets
    std::uint32_t frames = 0;
};

TEST(UiDrawing, a_theme_whose_files_arrive_later_holds_the_script_until_it_is_on_screen) {
    const auto device = software_device();
    ASSERT_NE(device, nullptr);
    engine_api::App app;
    testing::install_test_ui(app, "test.theme\nassert.ui_fonts_loaded\nquit\n", {.device = device});
    auto source = std::make_unique<testing::FolderSource>(RETREAT_SANDBOX_ASSETS, true);
    app.insert_resource(LateFiles{.source = source.get()});
    app.world().resource<engine_core::Assets>().source = std::move(source);
    engine_api::register_command(
        app, "test.theme", "test.theme", [](engine_api::World& world, const engine_api::CommandArgs& /*args*/) {
            world.resource<engine_api::UiTheme>() = fonts("fonts/Cinzel.ttf", "fonts/AlegreyaSans-Medium.ttf");
            return engine_api::CommandResult(engine_api::CommandOutcome::proceed());
        });
    app.add_system(engine_api::Schedule::Last, engine_api::system_desc("test.deliver", [](engine_api::World& world) {
                       auto& late = world.resource<LateFiles>();
                       if (++late.frames % 5 == 0) {
                           late.source->deliver();
                       }
                   }));
    EXPECT_EQ(testing::run(app), "");
    EXPECT_GE(app.world().resource<const LateFiles>().frames, 10U) << "the script waited for both files";
}

TEST(UiDrawing, an_app_that_draws_nothing_needs_no_font) {
    EXPECT_EQ(run_with_theme(nullptr, fonts("fonts/Nowhere.ttf", ""), "wait 3\nassert.ui_fonts_loaded\nquit\n"), "");
}

TEST(UiDrawing, a_shown_panel_is_on_screen_in_the_same_frame) {
    const auto device = software_device();
    ASSERT_NE(device, nullptr);
    engine_render::Renderer renderer(*device, 320, 240);
    engine_api::App app;
    testing::install_test_ui(app, "ui.show_panel menu\nquit\n", {.device = device, .width = 320, .height = 240});
    ASSERT_EQ(testing::run(app), "");
    draw_ui(app.world(), renderer);
    renderer.render_frame();
    engine_gpu::Pixels pixels;
    device->read_pixels(renderer.color(), [&pixels](engine_gpu::Pixels done) { pixels = std::move(done); });
    EXPECT_EQ(device->error(), "");
    ASSERT_EQ(pixels.width, 320U);
    // The middle of the menu differs from the empty corner.
    const std::size_t middle = (static_cast<std::size_t>(120) * 320 + 100 + 20) * 4;
    EXPECT_NE(pixels.rgba[middle], pixels.rgba[0]);
}

TEST(UiDrawing, a_button_wears_its_state_art_or_else_the_normal_art) {
    engine_api::UiTheme theme;
    theme.art.button = engine_api::UiFrameArt("ui/button.png", 8.0F);
    theme.art.button_pressed = engine_api::UiFrameArt("ui/button_pressed.png", 8.0F);
    const ImageSizes sizes{{"ui/button.png", {48, 48}}, {"ui/button_pressed.png", {48, 48}}};
    const std::string css = stylesheet(theme, sizes, {.title = "t", .body = "b"});
    const auto rule = [&css](const std::string& selector) {
        const std::size_t start = css.find(selector);
        EXPECT_NE(start, std::string::npos) << selector;
        return start == std::string::npos ? std::string() : css.substr(start, css.find('}', start) - start);
    };
    EXPECT_NE(rule(".btn:hover").find("art-button"), std::string::npos) << rule(".btn:hover");
    EXPECT_NE(rule(".btn:active").find("art-press"), std::string::npos) << rule(".btn:active");
}

engine_gpu::Pixels drawn(engine_gpu::GpuDevice& device, const std::string& script) {
    engine_render::Renderer renderer(device, 320, 240);
    engine_api::App app;
    testing::install_test_ui(app, script, {.device = &device, .width = 320, .height = 240});
    EXPECT_EQ(testing::run(app), "");
    draw_ui(app.world(), renderer);
    renderer.render_frame();
    engine_gpu::Pixels pixels;
    device.read_pixels(renderer.color(), [&pixels](engine_gpu::Pixels done) { pixels = std::move(done); });
    return pixels;
}

TEST(UiDrawing, a_cleared_panel_leaves_no_background) {
    const auto device = software_device();
    ASSERT_NE(device, nullptr);
    const auto plain = drawn(*device, "ui.set_text status X\nwait 2\nquit\n");
    const auto cleared = drawn(*device,
                               "ui.set_text status X\nui.set_panel status 1 0 0 1\nwait 2\n"
                               "ui.clear_panel status\nwait 2\nquit\n");
    EXPECT_EQ(plain.rgba, cleared.rgba);
}

TEST(UiDrawing, a_click_survives_another_element_appearing_while_the_button_is_held) {
    const auto device = software_device();
    ASSERT_NE(device, nullptr);
    engine_api::App app;
    // The first button of the centered menu, in the default 1280x720 view.
    testing::install_test_ui(app,
                             "ui.show_panel menu\nwait 2\ninput.pointer_move 640 350\nwait 2\n"
                             "input.pointer_press left\nwait 2\nui.set_text status appears\nwait 2\n"
                             "input.pointer_release left\nwait 3\nassert.test_presses 1\nquit\n",
                             {.device = device});
    app.world().resource<engine_input::PointerFacts>().has_window = true;  // as the platform says of a window
    EXPECT_EQ(testing::run(app), "");
}

std::string compile_glsl(EShLanguage stage, const std::string& source) {
    glslang::TShader shader(stage);
    const char* text = source.c_str();
    shader.setStrings(&text, 1);
    return shader.parse(GetDefaultResources(), 100, false, EShMsgDefault) ? "" : shader.getInfoLog();
}

TEST(UiDrawing, the_webgl2_translation_compiles_as_glsl_es_300) {
    glslang::InitializeProcess();
    const engine_gpu::ShaderSource source = ui_shader();
    EXPECT_EQ(compile_glsl(EShLangVertex, source.glsl_vertex), "");
    EXPECT_EQ(compile_glsl(EShLangFragment, source.glsl_fragment), "");
    glslang::FinalizeProcess();
}

}  // namespace
}  // namespace retreat::engine_ui
