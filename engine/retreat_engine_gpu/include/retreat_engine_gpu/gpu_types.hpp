// The plain data of the graphics interface: handles, descriptors, draws and passes. Conventions are WebGPU's:
// texture origin top-left, clip z in [0, 1], CCW front faces. WebGL2 limits are the baseline (constants below):
// uniform buffers only, no storage buffers, no compute, no base vertex or first instance.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace retreat::engine_gpu {

// ---- Baseline limits (the smaller of WebGPU and WebGL2; the device refuses more). ----
inline constexpr std::uint32_t max_bind_groups = 4;
inline constexpr std::uint32_t max_vertex_buffers = 4;
inline constexpr std::uint32_t max_color_attachments = 4;
/// Dynamic uniform offsets are multiples of this.
inline constexpr std::uint32_t uniform_offset_alignment = 256;
/// The largest uniform block a binding may expose (WebGL2's guaranteed MAX_UNIFORM_BLOCK_SIZE).
inline constexpr std::uint32_t max_uniform_binding_size = 16384;
/// The largest sampled texture (WebGL2's guaranteed MAX_TEXTURE_SIZE). Render targets are not limited by it: a window
/// can be wider, and a WebGL2 context that draws one supports it.
inline constexpr std::uint32_t max_texture_size = 2048;
/// The only multisample counts (WebGPU's).
inline constexpr std::uint32_t msaa_samples = 4;

// ---- Handles. ----
/// Generation 0 is the null handle. A destroyed handle never becomes valid again: using it is reported by
/// `GpuDevice::error()`.
template <typename Tag>
struct Handle {
    std::uint32_t index = 0;
    std::uint32_t generation = 0;

    [[nodiscard]] explicit operator bool() const {
        return generation != 0;
    }
    friend bool operator==(const Handle&, const Handle&) = default;
};
using BufferId = Handle<struct BufferTag>;
using TextureId = Handle<struct TextureTag>;
using SamplerId = Handle<struct SamplerTag>;
using BindGroupLayoutId = Handle<struct BindGroupLayoutTag>;
using BindGroupId = Handle<struct BindGroupTag>;
using PipelineId = Handle<struct PipelineTag>;

// ---- Resources. ----
enum class BufferUsage : std::uint8_t { Vertex, Index, Uniform };

/// Rgba8UnormSrgb stores sRGB: shaders read and write linear values, blending happens in linear.
enum class TextureFormat : std::uint8_t { Rgba8Unorm, Rgba8UnormSrgb, Depth24Plus, Depth32Float };

[[nodiscard]] constexpr bool is_depth_format(TextureFormat format) {
    return format == TextureFormat::Depth24Plus || format == TextureFormat::Depth32Float;
}

struct TextureDesc {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TextureFormat format = TextureFormat::Rgba8Unorm;
    bool sampled = true;
    bool render_target = false;
    std::uint32_t mip_levels = 1;
    /// 1 or msaa_samples. A multisampled texture is only an attachment (never sampled, written or read back).
    std::uint32_t samples = 1;
};

enum class Filter : std::uint8_t { Nearest, Linear };
enum class AddressMode : std::uint8_t { ClampToEdge, Repeat, MirrorRepeat };
enum class CompareFunction : std::uint8_t { Always, Less, LessEqual, Greater, GreaterEqual };

struct SamplerDesc {
    Filter filter = Filter::Linear;
    Filter mip_filter = Filter::Linear;
    AddressMode address = AddressMode::Repeat;
    /// The v (vertical) direction, when it differs from `address`.
    std::optional<AddressMode> address_v{};
    /// Above 1 needs both filters linear.
    std::uint16_t max_anisotropy = 1;
    /// Set: a comparison sampler (`sampler_comparison`, for depth textures such as shadow maps).
    std::optional<CompareFunction> compare{};
};

// ---- Bindings. ----
enum class BindingType : std::uint8_t { Uniform, Texture, DepthTexture, Sampler, ComparisonSampler };
enum class ShaderStages : std::uint8_t { Vertex, Fragment, VertexAndFragment };

struct BindingDesc {
    std::uint32_t binding = 0;
    BindingType type = BindingType::Uniform;
    ShaderStages stages = ShaderStages::VertexAndFragment;
    /// Uniform only: the draw supplies an offset (at most one dynamic binding per group).
    bool dynamic_offset = false;
    /// Uniform only: bytes the shader sees (at most max_uniform_binding_size).
    std::uint32_t size = 0;
};

struct BindGroupLayoutDesc {
    std::vector<BindingDesc> bindings{};
};

struct BindGroupEntry {
    std::uint32_t binding = 0;
    BufferId buffer{};                // Uniform
    std::uint32_t buffer_offset = 0;  // Uniform; a multiple of uniform_offset_alignment
    TextureId texture{};              // Texture, DepthTexture
    SamplerId sampler{};              // Sampler, ComparisonSampler
};

// ---- Shaders and pipelines. ----
/// One `@group/@binding` a WGSL source declares (written by the shader build).
struct ShaderBinding {
    std::uint32_t group = 0;
    std::uint32_t binding = 0;
    BindingType type = BindingType::Uniform;
};

/// One uniform of the GLSL translation and the WGSL binding(s) behind it (written by the shader build). A sampler
/// uniform is a (texture, sampler) pair; sampler_group -1: no sampler.
struct GlslUniform {
    std::string name{};
    std::uint32_t group = 0;
    std::uint32_t binding = 0;
    int sampler_group = -1;
    int sampler_binding = -1;
};

/// Made by `retreat_embed_shaders` (cmake/shaders.cmake) from one WGSL file. Entry points are `vs_main` and
/// `fs_main`; a source without `fs_main` is depth-only.
/// A pipeline made with `create_checked_pipeline`: it is compiled without failing the device, and drawn only when
/// Ready.
enum class PipelineState : std::uint8_t { Pending, Ready, Failed };

struct PipelineStatus {
    PipelineState state = PipelineState::Ready;
    /// Why it failed: one `line:column: message` per compile error where the backend knows them.
    std::string message{};
};

struct ShaderSource {
    std::string name{};
    std::string wgsl{};
    std::string glsl_vertex{};
    std::string glsl_fragment{};
    /// The source has `fs_main`; without it the shader is depth-only.
    bool has_fragment = true;
    std::vector<ShaderBinding> bindings{};
    std::vector<GlslUniform> glsl_uniforms{};
};

enum class VertexFormat : std::uint8_t { Float32x2, Float32x3, Float32x4, Unorm8x4, Uint8x4 };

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

enum class BlendMode : std::uint8_t { Opaque, Alpha, AlphaPremultiplied, Additive };
enum class CullMode : std::uint8_t { None, Back, Front };

struct DepthState {
    TextureFormat format = TextureFormat::Depth24Plus;
    bool write = true;
    CompareFunction compare = CompareFunction::Less;
    /// Added to the depth (shadow acne): constant units plus a factor of the slope.
    std::int32_t bias = 0;
    float bias_slope = 0.0F;
};

struct PipelineDesc {
    ShaderSource shader{};
    std::vector<VertexBufferLayout> vertex_buffers{};
    /// Index = group number. Must cover every binding the shader declares.
    std::vector<BindGroupLayoutId> layouts{};
    /// Empty: a depth-only pipeline.
    std::vector<TextureFormat> color_formats{};
    std::optional<DepthState> depth{};
    /// One blend mode for every color attachment (WebGL2 has no per-attachment blending).
    BlendMode blend = BlendMode::Opaque;
    CullMode cull = CullMode::Back;
    std::uint32_t samples = 1;
};

// ---- Draws and passes. ----
struct GroupUse {
    BindGroupId group{};
    std::uint32_t dynamic_offset = 0;  // used when the group's layout has a dynamic binding
};

struct VertexSlot {
    BufferId buffer{};
    std::uint32_t offset = 0;  // bytes; a multiple of 4
};

struct Rect {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

enum class IndexFormat : std::uint8_t { Uint16, Uint32 };

struct Draw {
    PipelineId pipeline{};
    std::array<GroupUse, max_bind_groups> groups{};
    std::array<VertexSlot, max_vertex_buffers> vertex_buffers{};
    /// With an index buffer, `count` indices from `first` are drawn; without, `count` vertices from `first`.
    BufferId index_buffer{};
    IndexFormat index_format = IndexFormat::Uint32;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t instance_count = 1;
    /// Only pixels inside it are written (target pixels from the top left, inside the target). Unset: all.
    std::optional<Rect> scissor{};
};

enum class LoadOp : std::uint8_t { Clear, Load };

struct ColorAttachment {
    TextureId texture{};
    /// Multisampled `texture` only: the single-sample texture it is resolved into at the end of the pass.
    TextureId resolve{};
    LoadOp load = LoadOp::Clear;
    /// Linear values (sRGB targets encode them), RGBA.
    std::array<float, 4> clear = {0.0F, 0.0F, 0.0F, 1.0F};
};

struct DepthAttachment {
    TextureId texture{};
    LoadOp load = LoadOp::Clear;
    float clear = 1.0F;
};

struct PassDesc {
    std::vector<ColorAttachment> colors{};
    std::optional<DepthAttachment> depth{};
    /// Unset: the whole target.
    std::optional<Rect> viewport{};
};

/// RGBA8 rows, top row first, as stored (sRGB targets: sRGB values).
struct Pixels {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba{};
    /// Set instead of the pixels when the read-back failed.
    std::string error{};
};

/// Live resources, for leak checks in tests.
struct DeviceStats {
    std::uint32_t buffers = 0;
    std::uint32_t textures = 0;
    std::uint32_t samplers = 0;
    std::uint32_t layouts = 0;
    std::uint32_t bind_groups = 0;
    std::uint32_t pipelines = 0;
    /// Destroyed but not yet released by `end_frame`.
    std::uint32_t pending_releases = 0;
};

}  // namespace retreat::engine_gpu
