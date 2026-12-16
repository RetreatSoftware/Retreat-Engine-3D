// The engine's one graphics interface. `GpuDevice` is the validating front: it owns the handles, the descriptors and
// the rules (the same on every backend), and calls a thin backend (src/backend.hpp): WebGPU (Dawn natively,
// emdawnwebgpu in the browser) or WebGL2 (browser only).
//
// Errors: a wrong call (stale handle, missing binding, feedback loop, over a baseline limit) is a programming error:
// the call does nothing, returns a null handle where it returns one, and the first message is kept in `error()`,
// which the host checks every frame. A lost device is reported there too and is not recovered: restart the app (or
// reload the page).
//
// Lifetime: `destroy` invalidates the handle at once; the backend object is released by the next `end_frame`, so a
// pass being recorded never loses what it draws with. Destroying a resource also invalidates every bind group that
// uses it. The destructor releases everything.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "retreat_engine_gpu/gpu_types.hpp"

namespace retreat::engine_gpu {

enum class BackendKind : std::uint8_t { WebGpu, WebGl2 };

class GpuBackend;

class GpuDevice {
public:
    explicit GpuDevice(std::unique_ptr<GpuBackend> backend);
    GpuDevice(const GpuDevice&) = delete;
    GpuDevice& operator=(const GpuDevice&) = delete;
    GpuDevice(GpuDevice&&) = delete;
    GpuDevice& operator=(GpuDevice&&) = delete;
    ~GpuDevice();

    [[nodiscard]] BackendKind backend() const;
    /// The adapter or GL renderer name, for logs.
    [[nodiscard]] std::string adapter_name() const;

    /// `size` bytes, zeroed.
    BufferId create_buffer(BufferUsage usage, std::size_t size);
    /// A buffer holding `data`.
    BufferId create_buffer(BufferUsage usage, std::span<const std::byte> data);
    /// `offset` is a multiple of 4. Passes recorded before this call keep the old contents.
    void write_buffer(BufferId buffer, std::span<const std::byte> data, std::size_t offset = 0);

    TextureId create_texture(const TextureDesc& desc);
    /// One mip level of a sampled RGBA8 texture, tightly packed rows, top row first.
    void write_texture(TextureId texture, std::uint32_t level, std::span<const std::uint8_t> rgba);
    SamplerId create_sampler(const SamplerDesc& desc);

    BindGroupLayoutId create_bind_group_layout(const BindGroupLayoutDesc& desc);
    BindGroupId create_bind_group(BindGroupLayoutId layout, std::span<const BindGroupEntry> entries);
    PipelineId create_pipeline(const PipelineDesc& desc);
    /// For a shader the engine does not vouch for (a material file): a compile error does not reach `error()`, it is
    /// reported by `pipeline_status`. Drawing with it before it is Ready is a programming error.
    PipelineId create_checked_pipeline(const PipelineDesc& desc);
    /// Where a checked pipeline stands (others are Ready). A destroyed handle is Failed.
    [[nodiscard]] PipelineStatus pipeline_status(PipelineId id);

    void destroy(BufferId id);
    void destroy(TextureId id);
    void destroy(SamplerId id);
    void destroy(BindGroupLayoutId id);
    void destroy(BindGroupId id);
    void destroy(PipelineId id);

    /// One render pass, submitted at once, with every draw of the pass (so a buffer written between two passes has
    /// the same effect on both backends).
    void render(const PassDesc& pass, std::span<const Draw> draws);

    /// Shows a single-sample Rgba8UnormSrgb texture on the window or canvas (the one place the picture is encoded
    /// for the screen: shaders/present.wgsl). No effect without a surface.
    void present(TextureId color);
    [[nodiscard]] bool has_surface() const;
    /// The window or canvas changed size. Render targets are the caller's to recreate.
    void resize_surface(std::uint32_t width, std::uint32_t height);

    /// Calls `done` with a single-sample color texture's pixels once all submitted work is finished: at once
    /// natively, later in the browser.
    void read_pixels(TextureId color, std::function<void(Pixels)> done);

    /// Readbacks whose callback has not run yet. Natively 0 once `read_pixels` returned, also when it gave up: no
    /// callback may be left to run while the device is torn down.
    [[nodiscard]] std::size_t reads_in_flight() const;

    /// Ends the frame: releases what was destroyed.
    void end_frame();

    [[nodiscard]] DeviceStats stats() const;
    /// The first error (see the file comment), or empty.
    [[nodiscard]] std::string error() const;

private:
    struct State;
    std::unique_ptr<GpuBackend> backend_;
    std::unique_ptr<State> state_;
};

/// What to draw into: a native window (HWND), a canvas selector, or nothing (headless).
struct SurfaceTarget {
    void* native_window = nullptr;  // HWND on Windows
    void* native_instance = nullptr;
    std::string canvas_selector{};
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
};

/// How long a native device creation may take before it fails.
inline constexpr std::uint32_t default_create_timeout_ms = 30000;

/// How long a native read-back waits for the GPU before it reports an error.
inline constexpr std::uint32_t default_read_timeout_ms = 30000;

struct DeviceRequest {
    SurfaceTarget surface{};
    bool software = false;  // WARP / SwiftShader
    std::uint32_t timeout_ms = default_create_timeout_ms;
    std::uint32_t read_timeout_ms = default_read_timeout_ms;
};

/// Called once with the device, or null and the reason. Synchronous natively; the browser calls it later.
using DeviceReady = std::function<void(std::unique_ptr<GpuDevice>, std::string)>;

void create_webgpu_device(const DeviceRequest& request, DeviceReady ready);
/// Browser only; natively `ready` gets null and the reason (so callers need no target check).
void create_webgl2_device(const DeviceRequest& request, const DeviceReady& ready);

}  // namespace retreat::engine_gpu
