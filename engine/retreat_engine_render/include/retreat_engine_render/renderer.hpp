// The renderer core: the frame graph every game draws through. Passes, in order:
//   "shadow"  depth only, the shadow map (`shadow_map`, sampled by "main")
//   "main"    multisampled scene into `scene_color_msaa`, resolved into `scene_color`
//   "ui"      over `scene_color` (kept), for the UI toolkit (task U1)
// then `present` shows `scene_color`. Later tasks (meshes, lights, skinning, effects) add draws to these passes.
//
// Colour: `scene_color` is Rgba8UnormSrgb, so shaders work and blend in linear light and the stored bytes are the
// sRGB picture (what `snapshot` reads); the screen is encoded once, in retreat_engine_gpu's present.wgsl.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_render/render_graph.hpp"

namespace retreat::engine_render {

inline constexpr std::string_view shadow_pass = "shadow";
inline constexpr std::string_view main_pass = "main";
inline constexpr std::string_view ui_pass = "ui";
inline constexpr std::string_view shadow_map_target = "shadow_map";
inline constexpr std::string_view scene_color_target = "scene_color";
inline constexpr std::uint32_t shadow_map_size = 2048;
inline constexpr engine_gpu::TextureFormat shadow_map_format = engine_gpu::TextureFormat::Depth32Float;
inline constexpr engine_gpu::TextureFormat scene_color_format = engine_gpu::TextureFormat::Rgba8UnormSrgb;
inline constexpr engine_gpu::TextureFormat scene_depth_format = engine_gpu::TextureFormat::Depth24Plus;
/// The sample count of "main": pipelines drawn there use it (Bevy's default, as in the Rust build).
inline constexpr std::uint32_t scene_samples = engine_gpu::msaa_samples;

class Renderer {
public:
    /// Creates the targets. Check `device.error()` afterwards.
    Renderer(engine_gpu::GpuDevice& device, std::uint32_t width, std::uint32_t height);
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;
    ~Renderer() = default;

    /// The window or canvas changed: the surface-sized targets are recreated (see RenderGraph::resize).
    void resize(std::uint32_t width, std::uint32_t height);
    [[nodiscard]] std::uint32_t width() const {
        return width_;
    }
    [[nodiscard]] std::uint32_t height() const {
        return height_;
    }

    [[nodiscard]] engine_gpu::GpuDevice& device() {
        return device_;
    }
    [[nodiscard]] const RenderGraph& graph() const {
        return graph_;
    }

    /// sRGB 0-1, as commands give colors.
    void set_clear_color(float red, float green, float blue);
    /// Adds a draw to this frame's pass `pass` ("shadow", "main", "ui"); ignored for an unknown name.
    void add_draw(std::string_view pass, const engine_gpu::Draw& draw);

    /// Runs the passes with the draws added since the last call, then clears them.
    void render_frame();
    /// Shows `scene_color` on the window or canvas and ends the frame (releases destroyed resources).
    void present();

    /// The finished picture: what `snapshot` reads.
    [[nodiscard]] engine_gpu::TextureId color() const {
        return graph_.texture(scene_color_target);
    }

private:
    engine_gpu::GpuDevice& device_;
    std::uint32_t width_;
    std::uint32_t height_;
    RenderGraph graph_;
    std::vector<std::vector<engine_gpu::Draw>> draws_;
};

}  // namespace retreat::engine_render
