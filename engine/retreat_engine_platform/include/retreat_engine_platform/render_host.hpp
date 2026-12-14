// The engine's drawing for task E3: owns the GPU device and draws one frame (a clear color and one lit test cube)
// so `snapshot` has something to capture on every backend. Task R1 replaces the frame renderer with the real one
// and keeps this shape: a resource that owns the device, a system in PostUpdate that draws and answers snapshot
// requests, commands to drive it.
//
// Windowed apps draw and present every frame. A headless app draws only when a snapshot is waiting (no window and
// no one watching), so four checks in parallel do not each render 64 frames a second. An app with no device
// (`--no-render`) draws nothing, and `snapshot` fails with that reason.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "retreat_engine_api/app.hpp"
#include "retreat_engine_gpu/gpu_device.hpp"
#include "retreat_engine_render/mesh_scene.hpp"
#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_render/test_scene.hpp"

namespace retreat::engine_platform {

// Size of the offscreen picture (the window's size natively, the canvas's in the browser, 1280x720 headless).
inline constexpr std::uint32_t default_render_width = 1280;
inline constexpr std::uint32_t default_render_height = 720;

struct RenderSettings {
    // sRGB 0-1. The Rust build's background (Bevy's default).
    float clear_r = 43.0F / 255.0F;
    float clear_g = 44.0F / 255.0F;
    float clear_b = 47.0F / 255.0F;
    // Proof scenes; while one is on it replaces the world's picture.
    bool cube_shown = false;
    // The proof scene (meshes, textures, shadows) and how many instanced cubes it adds.
    bool field_shown = false;
    std::uint32_t instances = 0;
};

// Read-backs that finished: the GPU calls back synchronously (native) or on a later frame (browser), so the callback
// only parks the pixels here (shared, so a late callback after shutdown is harmless) and the PreUpdate system
// `render.finish_snapshots` stores them. The World is only ever changed inside schedules.
struct ReadbackInbox {
    struct Entry {
        std::string name;
        // PendingCommandWork::epoch when the picture was asked for: a late picture of abandoned work is dropped.
        std::uint64_t epoch = 0;
        engine_gpu::Pixels pixels;
    };
    std::vector<Entry> done;
};

// The set the draw system is in; the UI task orders its pass before it and the capture happens after.
inline constexpr std::string_view render_systems_set = "render.systems";

// A resource.
struct RenderHost {
    std::shared_ptr<ReadbackInbox> inbox = std::make_shared<ReadbackInbox>();
    // Null: nothing is drawn (`--no-render`).
    std::unique_ptr<engine_gpu::GpuDevice> device;
    // The frame is shown on a window or canvas every frame.
    bool presents = false;
    std::unique_ptr<engine_render::Renderer> renderer;
    std::unique_ptr<engine_render::TestScene> scene;
    std::unique_ptr<engine_render::MeshScene> meshes;
    // The first GPU error was already reported to the script.
    bool error_reported = false;
};

// Inserts RenderHost (taking the device; null for no rendering), RenderSettings and SnapshotRequests, registers
// `snapshot`, `render.clear_color`, `render.test_cube`, `render.test_scene`, `render.test_instances`,
// `render.resize` and `render.benchmark`, and the PostUpdate system `render.draw_frame`.
// Install id `engine.render_host`. The GPU device is created by the platform layer (it knows the window).
/// Meshes the view holds now: not hidden and inside the active camera's frustum (0 without a GPU or a camera).
[[nodiscard]] std::size_t visible_mesh_count(engine_api::World& world);

/// `perf.*` and the count asserts (perf.cpp). Needs install_render_host.
void install_perf(engine_api::App& app);

void install_render_host(engine_api::App& app, std::unique_ptr<engine_gpu::GpuDevice> device, bool presents);

// The window or canvas changed size (nothing without a renderer, or for a size of zero: a minimized window).
void resize_render(engine_api::World& world, std::uint32_t width, std::uint32_t height);

}  // namespace retreat::engine_platform
