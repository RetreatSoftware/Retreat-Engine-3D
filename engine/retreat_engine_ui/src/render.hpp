// RmlUi's render interface on the engine's GpuDevice. Geometry is transformed on the CPU into one vertex and index
// buffer per frame and drawn in the renderer's "ui" pass, one draw per run of equal texture and scissor. Colors and
// textures blend premultiplied in linear light (shaders/ui.wgsl, images.hpp). Not implemented, because the engine's
// view never asks for them: clip masks, layers and filters, gradients other than linear.
#pragma once

#include <RmlUi/Core/RenderInterface.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_ui/images.hpp"

namespace retreat::engine_ui {

// The image a stylesheet names (straight alpha), or null when there is none. Loaded before it is asked for.
using ImageSource = std::function<const UiImage*(std::string_view)>;

class UiRenderInterface final : public Rml::RenderInterface {
public:
    UiRenderInterface(engine_gpu::GpuDevice& device, ImageSource images);
    UiRenderInterface(const UiRenderInterface&) = delete;
    UiRenderInterface& operator=(const UiRenderInterface&) = delete;
    UiRenderInterface(UiRenderInterface&&) = delete;
    UiRenderInterface& operator=(UiRenderInterface&&) = delete;
    // Its GPU resources end with the device (RmlUi releases textures through ReleaseTexture at shutdown).
    ~UiRenderInterface() override = default;

    // Starts a frame of `width` x `height` pixels; RmlUi's Context::Render fills it.
    void begin_frame(std::uint32_t width, std::uint32_t height);
    // Uploads the frame's geometry and adds its draws to the renderer's "ui" pass.
    void add_draws(engine_render::Renderer& renderer);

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
    void SetTransform(const Rml::Matrix4f* transform) override;
    // `linear-gradient` only: its stops are baked into a strip texture and each vertex gets its place on the line.
    Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) override;
    void RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                      Rml::TextureHandle texture) override;
    void ReleaseShader(Rml::CompiledShaderHandle shader) override;

private:
    struct Vertex {
        std::array<float, 4> position;
        std::array<std::uint8_t, 4> color;
        std::array<float, 2> uv;
    };
    struct Geometry {
        Rml::Span<const Rml::Vertex> vertices;
        Rml::Span<const int> indices;
    };
    struct Texture {
        engine_gpu::TextureId texture;
        engine_gpu::BindGroupId group;
    };
    struct Gradient {
        Rml::Vector2f start;
        Rml::Vector2f line;
        Rml::TextureHandle strip = 0;
    };
    struct Batch {
        engine_gpu::BindGroupId group;
        std::optional<engine_gpu::Rect> scissor;
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };
    struct Buffer {
        engine_gpu::BufferId id;
        std::size_t capacity = 0;
    };

    // `bytes` are already what the texture holds (images.hpp).
    Rml::TextureHandle add_texture(const std::vector<std::uint8_t>& bytes, std::uint32_t width, std::uint32_t height);
    void append(const Geometry& geometry, Rml::Vector2f translation, Rml::TextureHandle texture,
                const Gradient* gradient);
    void upload(Buffer& buffer, engine_gpu::BufferUsage usage, std::span<const std::byte> data);

    engine_gpu::GpuDevice& device_;
    ImageSource images_;
    engine_gpu::PipelineId pipeline_;
    engine_gpu::BindGroupLayoutId texture_layout_;
    engine_gpu::BindGroupId frame_group_;
    engine_gpu::BufferId frame_uniform_;
    engine_gpu::SamplerId sampler_;
    Buffer vertex_buffer_;
    Buffer index_buffer_;
    Rml::TextureHandle white_ = 0;

    std::map<Rml::CompiledGeometryHandle, Geometry> geometries_;
    std::map<Rml::TextureHandle, Texture> textures_;
    std::map<Rml::CompiledShaderHandle, Gradient> gradients_;
    std::uintptr_t next_handle_ = 1;

    std::uint32_t width_ = 1;
    std::uint32_t height_ = 1;
    std::vector<Vertex> vertices_;
    std::vector<std::uint32_t> indices_;
    std::vector<Batch> batches_;
    bool scissor_enabled_ = false;
    Rml::Rectanglei scissor_;
    std::optional<Rml::Matrix4f> transform_;
};

}  // namespace retreat::engine_ui
