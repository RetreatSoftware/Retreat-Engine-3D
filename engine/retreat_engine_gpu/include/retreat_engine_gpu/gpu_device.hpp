// The engine's one graphics interface (lifted from spike R by task E3; task R1 extends it). Two backends:
// WebGPU (webgpu.h: Dawn natively, emdawnwebgpu in the browser) and WebGL2 (browser only).
// Conventions are WebGPU's: texture origin top-left, clip z in [0, 1], CCW front faces.
// WebGL2 limits are the baseline: uniform buffers only, no storage buffers, no compute.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace retreat::engine_gpu {

enum class BackendKind : std::uint8_t { WebGpu, WebGl2 };

struct BufferId {
    std::uint32_t id = 0;
};
struct TextureId {
    std::uint32_t id = 0;
};
struct SamplerId {
    std::uint32_t id = 0;
};
struct PipelineId {
    std::uint32_t id = 0;
};
struct BindGroupId {
    std::uint32_t id = 0;
};

enum class BufferUsage : std::uint8_t { Vertex, Index, Uniform };

enum class TextureFormat : std::uint8_t { Rgba8Unorm, Rgba8UnormSrgb, Depth24Plus };

enum class TextureUsage : std::uint8_t { Sampled, RenderTarget };

struct TextureDesc {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TextureFormat format = TextureFormat::Rgba8Unorm;
    TextureUsage usage = TextureUsage::Sampled;
};

struct SamplerDesc {
    bool linear = true;
    bool repeat = true;
};

enum class VertexFormat : std::uint8_t { Float32x2, Float32x3, Float32x4, Unorm8x4 };

struct VertexAttribute {
    std::uint32_t location = 0;
    VertexFormat format = VertexFormat::Float32x3;
    std::uint32_t offset = 0;
};

struct VertexBufferLayout {
    std::uint32_t stride = 0;
    bool per_instance = false;
    std::vector<VertexAttribute> attributes{};
};

/// Names the GLSL that Tint wrote for a binding, so the WebGL2 backend can find it.
enum class BindingKind : std::uint8_t { Uniform, Texture, Sampler };

struct BindingLayout {
    std::uint32_t binding = 0;  // @group(0) @binding(n)
    BindingKind kind = BindingKind::Uniform;
    /// The WGSL variable's name. Tint's GLSL names combined samplers after it (WebGL2).
    std::string name{};
};

/// One WGSL source, plus the GLSL ES 3.00 that the build translated from it (empty natively).
struct ShaderSource {
    std::string wgsl{};
    std::string glsl_vertex{};
    std::string glsl_fragment{};
};

struct PipelineDesc {
    ShaderSource shader{};  // entry points `vs_main` and `fs_main`
    std::vector<VertexBufferLayout> vertex_buffers{};
    std::vector<BindingLayout> bindings{};
    TextureFormat color_format = TextureFormat::Rgba8Unorm;
    bool depth = true;
    /// Source over destination with premultiplied alpha (UI); off: opaque.
    bool blend_premultiplied = false;
    bool cull_back_faces = true;
};

struct BindGroupEntry {
    std::uint32_t binding = 0;
    BufferId buffer{};    // Uniform
    TextureId texture{};  // Texture
    SamplerId sampler{};  // Sampler
};

struct PassDesc {
    TextureId color{};  // a RenderTarget texture
    TextureId depth{};  // a Depth24Plus RenderTarget texture; id 0: no depth attachment
    std::array<float, 4> clear_color = {0.0F, 0.0F, 0.0F, 1.0F};
};

struct ScissorRect {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct Draw {
    PipelineId pipeline{};
    BindGroupId bind_group{};
    std::vector<BufferId> vertex_buffers{};
    std::uint32_t vertex_count = 0;
    std::uint32_t instance_count = 1;
    /// With an index buffer (32-bit indices) `index_count` indices from `first_index` are drawn
    /// instead of `vertex_count` vertices.
    BufferId index_buffer{};
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    /// Only pixels inside it are written, in target pixels from the top left; clipped to the target
    /// by the caller. Width or height 0: the whole target.
    ScissorRect scissor{};
};

/// RGBA8 rows, top row first.
struct Pixels {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba{};
};

class GpuDevice {
public:
    GpuDevice() = default;
    GpuDevice(const GpuDevice&) = delete;
    GpuDevice& operator=(const GpuDevice&) = delete;
    GpuDevice(GpuDevice&&) = delete;
    GpuDevice& operator=(GpuDevice&&) = delete;
    virtual ~GpuDevice() = default;

    [[nodiscard]] virtual BackendKind backend() const = 0;
    /// The adapter or GL renderer name, for logs.
    [[nodiscard]] virtual std::string adapter_name() const = 0;

    virtual BufferId create_buffer(BufferUsage usage, std::span<const std::byte> data) = 0;
    virtual void write_buffer(BufferId buffer, std::span<const std::byte> data) = 0;
    /// The id must not be used again. Call after the last `render` that draws with it.
    virtual void destroy_buffer(BufferId buffer) = 0;
    virtual void destroy_texture(TextureId texture) = 0;
    virtual void destroy_bind_group(BindGroupId group) = 0;
    /// `rgba` is empty for render targets.
    virtual TextureId create_texture(const TextureDesc& desc, std::span<const std::uint8_t> rgba) = 0;
    virtual SamplerId create_sampler(const SamplerDesc& desc) = 0;
    virtual PipelineId create_pipeline(const PipelineDesc& desc) = 0;
    virtual BindGroupId create_bind_group(PipelineId pipeline, std::span<const BindGroupEntry> entries) = 0;

    /// One render pass: clear color and depth, then the draws in order.
    virtual void render(const PassDesc& pass, std::span<const Draw> draws) = 0;
    /// Shows a color target on the window or canvas. No effect without one.
    virtual void present(TextureId color) = 0;
    /// Calls `done` with the color target's pixels once all submitted work is finished: at once
    /// natively, later in the browser.
    virtual void read_pixels(TextureId color, std::function<void(Pixels)> done) = 0;
    /// The first GPU error (validation, shader compile), or empty. Checked after setup and frames.
    [[nodiscard]] virtual std::string error() const = 0;
};

/// What to draw into: a native window (HWND), a canvas selector, or nothing (headless).
struct SurfaceTarget {
    void* native_window = nullptr;  // HWND on Windows
    void* native_instance = nullptr;
    std::string canvas_selector{};
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
};

struct DeviceRequest {
    SurfaceTarget surface{};
    bool software = false;  // WARP / SwiftShader
};

/// Called once with the device, or null and the reason. Synchronous natively; the browser calls it later.
using DeviceReady = std::function<void(std::unique_ptr<GpuDevice>, std::string)>;

void create_webgpu_device(const DeviceRequest& request, DeviceReady ready);
/// Browser only; natively `ready` gets null and the reason (so callers need no target check).
void create_webgl2_device(const DeviceRequest& request, const DeviceReady& ready);

}  // namespace retreat::engine_gpu
