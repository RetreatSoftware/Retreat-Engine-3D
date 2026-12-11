// RmlUi's render interface on GpuDevice. Geometry is transformed on the CPU into one vertex and index
// batch per frame, so there is one pipeline, one uniform (the target size) and one draw per run of
// equal texture and scissor. Colours and textures are premultiplied and blended as stored sRGB bytes
// into an Rgba8Unorm target, as browsers do. Not implemented (record in CLAUDE.md "C++ UI"): clip
// masks, layers and filters (box-shadow, backdrop filters), other gradient kinds.
#pragma once

#include <RmlUi/Core/RenderInterface.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "retreat_spike_render/gpu_device.hpp"

namespace retreat_spike_ui {

struct FrameStats {
    std::uint32_t draws = 0;
    std::uint32_t vertices = 0;
    std::uint32_t indices = 0;
};

class UiRenderer final : public Rml::RenderInterface {
public:
    /// `asset_root` holds `ui/<name>.png`, which a stylesheet names as `art/<name>.png`.
    UiRenderer(retreat_spike_render::GpuDevice& device, std::uint32_t width, std::uint32_t height,
               std::string asset_root);
    UiRenderer(const UiRenderer&) = delete;
    UiRenderer& operator=(const UiRenderer&) = delete;
    UiRenderer(UiRenderer&&) = delete;
    UiRenderer& operator=(UiRenderer&&) = delete;
    /// Destroys its textures and buffers (call `Rml::Shutdown` first). The pipeline and sampler stay:
    /// GpuDevice cannot destroy them.
    ~UiRenderer() override;

    void begin_frame();
    /// Draws the batched geometry over `clear` into `target` and releases what RmlUi let go of.
    void end_frame(retreat_spike_render::TextureId target, const std::array<float, 4>& clear);

    [[nodiscard]] const FrameStats& stats() const {
        return stats_;
    }

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;
    void EnableClipMask(bool enable) override;
    void SetTransform(const Rml::Matrix4f* transform) override;
    /// Only `linear-gradient`: its stops are baked into a strip texture and each vertex gets its
    /// place along the gradient line, which interpolates exactly.
    Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) override;
    void RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                      Rml::TextureHandle texture) override;
    void ReleaseShader(Rml::CompiledShaderHandle shader) override;

private:
    struct Vertex {
        float position[4];
        std::uint8_t color[4];
        float uv[2];
    };
    struct Geometry {
        Rml::Span<const Rml::Vertex> vertices;
        Rml::Span<const int> indices;
    };
    struct Texture {
        retreat_spike_render::TextureId texture;
        retreat_spike_render::BindGroupId group;
    };
    struct Gradient {
        Rml::Vector2f start;
        Rml::Vector2f line;
        Rml::TextureHandle strip = 0;
    };
    struct Batch {
        retreat_spike_render::BindGroupId group;
        retreat_spike_render::ScissorRect scissor;
        std::uint32_t first_index = 0;
        std::uint32_t index_count = 0;
    };

    Rml::TextureHandle add_texture(std::span<const std::uint8_t> rgba, std::uint32_t width, std::uint32_t height);
    void append(const Geometry& geometry, Rml::Vector2f translation, Rml::TextureHandle texture,
                const Gradient* gradient);
    [[nodiscard]] std::optional<retreat_spike_render::ScissorRect> current_scissor() const;
    void upload(retreat_spike_render::BufferId& buffer, std::size_t& capacity, retreat_spike_render::BufferUsage usage,
                std::span<const std::byte> data);

    retreat_spike_render::GpuDevice& device_;
    std::uint32_t width_;
    std::uint32_t height_;
    std::string asset_root_;
    retreat_spike_render::PipelineId pipeline_;
    retreat_spike_render::BufferId frame_uniform_;
    retreat_spike_render::SamplerId sampler_;
    retreat_spike_render::BufferId vertex_buffer_;
    retreat_spike_render::BufferId index_buffer_;
    std::size_t vertex_capacity_ = 0;
    std::size_t index_capacity_ = 0;
    Rml::TextureHandle white_ = 0;

    std::map<Rml::CompiledGeometryHandle, Geometry> geometries_;
    std::map<Rml::TextureHandle, Texture> textures_;
    std::map<Rml::CompiledShaderHandle, Gradient> gradients_;
    std::vector<Texture> released_;
    std::uintptr_t next_handle_ = 1;

    std::vector<Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    std::vector<Batch> batches_;
    bool scissor_enabled_ = false;
    Rml::Rectanglei scissor_;
    std::optional<Rml::Matrix4f> transform_;
    FrameStats stats_;
};

}  // namespace retreat_spike_ui
