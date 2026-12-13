#include "render.hpp"

#include <RmlUi/Core/DecorationTypes.h>
#include <RmlUi/Core/Dictionary.h>

#include <algorithm>
#include <array>
#include <cstddef>

#include "ui_shaders_generated.hpp"

namespace retreat::engine_ui {
namespace {

using engine_gpu::BindGroupEntry;
using engine_gpu::BindingType;
using engine_gpu::BufferUsage;
using engine_gpu::ShaderStages;
using engine_gpu::TextureFormat;
using engine_gpu::VertexFormat;

constexpr std::uint32_t gradient_texels = 256;

bool same(const std::optional<engine_gpu::Rect>& a, const std::optional<engine_gpu::Rect>& b) {
    return a.has_value() == b.has_value() &&
           (!a || (a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height));
}

}  // namespace

UiRenderInterface::UiRenderInterface(engine_gpu::GpuDevice& device, ImageSource images)
    : device_(device), images_(std::move(images)) {
    const engine_gpu::BindGroupLayoutId frame_layout = device_.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Uniform, .stages = ShaderStages::Vertex, .size = 16}}});
    texture_layout_ = device_.create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 1, .type = BindingType::Sampler, .stages = ShaderStages::Fragment}}});
    engine_gpu::PipelineDesc desc;
    desc.shader = ui_shader();
    desc.vertex_buffers = {
        {.stride = sizeof(Vertex),
         .attributes = {{.location = 0, .format = VertexFormat::Float32x4, .offset = offsetof(Vertex, position)},
                        {.location = 1, .format = VertexFormat::Unorm8x4, .offset = offsetof(Vertex, color)},
                        {.location = 2, .format = VertexFormat::Float32x2, .offset = offsetof(Vertex, uv)}}}};
    desc.layouts = {frame_layout, texture_layout_};
    desc.color_formats = {engine_render::scene_color_format};
    desc.blend = engine_gpu::BlendMode::AlphaPremultiplied;
    desc.cull = engine_gpu::CullMode::None;
    pipeline_ = device_.create_pipeline(desc);

    frame_uniform_ = device_.create_buffer(BufferUsage::Uniform, std::size_t{16});
    const std::array<BindGroupEntry, 1> frame{BindGroupEntry{.binding = 0, .buffer = frame_uniform_}};
    frame_group_ = device_.create_bind_group(frame_layout, frame);
    sampler_ = device_.create_sampler(
        {.mip_filter = engine_gpu::Filter::Nearest, .address = engine_gpu::AddressMode::ClampToEdge});
    white_ = add_texture({255, 255, 255, 255}, 1, 1);
}

Rml::TextureHandle UiRenderInterface::add_texture(const std::vector<std::uint8_t>& bytes, std::uint32_t width,
                                                  std::uint32_t height) {
    Texture texture;
    texture.texture =
        device_.create_texture({.width = width, .height = height, .format = TextureFormat::Rgba8UnormSrgb});
    device_.write_texture(texture.texture, 0, bytes);
    const std::array<BindGroupEntry, 2> entries{BindGroupEntry{.binding = 0, .texture = texture.texture},
                                                BindGroupEntry{.binding = 1, .sampler = sampler_}};
    texture.group = device_.create_bind_group(texture_layout_, entries);
    const Rml::TextureHandle handle = next_handle_++;
    textures_.emplace(handle, texture);
    return handle;
}

void UiRenderInterface::begin_frame(std::uint32_t width, std::uint32_t height) {
    width_ = width;
    height_ = height;
    vertices_.clear();
    indices_.clear();
    batches_.clear();
    transform_.reset();
    scissor_enabled_ = false;
}

void UiRenderInterface::upload(Buffer& buffer, BufferUsage usage, std::span<const std::byte> data) {
    if (data.size() > buffer.capacity) {
        if (buffer.id) {
            device_.destroy(buffer.id);
        }
        buffer.capacity = std::max(data.size(), buffer.capacity * 2);
        buffer.id = device_.create_buffer(usage, buffer.capacity);
    }
    device_.write_buffer(buffer.id, data);
}

void UiRenderInterface::add_draws(engine_render::Renderer& renderer) {
    if (batches_.empty()) {
        return;
    }
    const std::array<float, 4> viewport{static_cast<float>(width_), static_cast<float>(height_), 0.0F, 0.0F};
    device_.write_buffer(frame_uniform_, std::as_bytes(std::span(viewport)));
    upload(vertex_buffer_, BufferUsage::Vertex, std::as_bytes(std::span<const Vertex>(vertices_)));
    upload(index_buffer_, BufferUsage::Index, std::as_bytes(std::span<const std::uint32_t>(indices_)));
    // The layout is in logical pixels; the target may be larger (a scaled display).
    const float sx = static_cast<float>(renderer.width()) / static_cast<float>(width_);
    const float sy = static_cast<float>(renderer.height()) / static_cast<float>(height_);
    for (const Batch& batch : batches_) {
        engine_gpu::Draw draw;
        draw.pipeline = pipeline_;
        draw.groups = {{{.group = frame_group_}, {.group = batch.group}}};
        draw.vertex_buffers = {{{.buffer = vertex_buffer_.id}}};
        draw.index_buffer = index_buffer_.id;
        draw.first = batch.first;
        draw.count = batch.count;
        if (batch.scissor) {
            const auto scaled = [](std::uint32_t value, float by, std::uint32_t limit) {
                return std::min(static_cast<std::uint32_t>(static_cast<float>(value) * by), limit);
            };
            const engine_gpu::Rect& clip = *batch.scissor;
            const std::uint32_t x = scaled(clip.x, sx, renderer.width());
            const std::uint32_t y = scaled(clip.y, sy, renderer.height());
            draw.scissor = engine_gpu::Rect{.x = x,
                                            .y = y,
                                            .width = scaled(clip.width, sx, renderer.width() - x),
                                            .height = scaled(clip.height, sy, renderer.height() - y)};
        }
        renderer.add_draw(engine_render::ui_pass, draw);
    }
}

Rml::CompiledGeometryHandle UiRenderInterface::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                               Rml::Span<const int> indices) {
    const Rml::CompiledGeometryHandle handle = next_handle_++;
    geometries_.emplace(handle, Geometry{.vertices = vertices, .indices = indices});  // RmlUi keeps both until released
    return handle;
}

void UiRenderInterface::append(const Geometry& geometry, Rml::Vector2f translation, Rml::TextureHandle texture,
                               const Gradient* gradient) {
    std::optional<engine_gpu::Rect> scissor;
    if (scissor_enabled_) {
        const int left = std::clamp(scissor_.Left(), 0, static_cast<int>(width_));
        const int top = std::clamp(scissor_.Top(), 0, static_cast<int>(height_));
        const int right = std::clamp(scissor_.Right(), 0, static_cast<int>(width_));
        const int bottom = std::clamp(scissor_.Bottom(), 0, static_cast<int>(height_));
        if (right <= left || bottom <= top) {
            return;  // nothing is visible
        }
        scissor = engine_gpu::Rect{.x = static_cast<std::uint32_t>(left),
                                   .y = static_cast<std::uint32_t>(top),
                                   .width = static_cast<std::uint32_t>(right - left),
                                   .height = static_cast<std::uint32_t>(bottom - top)};
    }
    const auto found = textures_.find(texture == 0 ? white_ : texture);
    if (found == textures_.end()) {
        return;
    }
    const auto base = static_cast<std::uint32_t>(vertices_.size());
    for (const Rml::Vertex& in : geometry.vertices) {
        const Rml::Vector2f at = in.position + translation;
        Rml::Vector4f position(at.x, at.y, 0.0F, 1.0F);
        if (transform_) {
            const Rml::Matrix4f& m = *transform_;  // column major: the product by hand
            position = m[0] * at.x + m[1] * at.y + m[3];
        }
        Vertex out{.position = {position.x, position.y, position.z, position.w},
                   .color = {in.colour.red, in.colour.green, in.colour.blue, in.colour.alpha},
                   .uv = {in.tex_coord.x, in.tex_coord.y}};
        if (gradient != nullptr) {
            const float squared = gradient->line.SquaredMagnitude();
            const float along =
                squared > 0.0F ? (in.position - gradient->start).DotProduct(gradient->line) / squared : 0.0F;
            // Texel centers: 0 and 1 land on the first and last stop's color.
            out.uv[0] = (along * static_cast<float>(gradient_texels - 1) + 0.5F) / static_cast<float>(gradient_texels);
            out.uv[1] = 0.5F;
        }
        vertices_.push_back(out);
    }
    const auto first = static_cast<std::uint32_t>(indices_.size());
    for (const int index : geometry.indices) {
        indices_.push_back(base + static_cast<std::uint32_t>(index));
    }
    const auto count = static_cast<std::uint32_t>(geometry.indices.size());
    const engine_gpu::BindGroupId group = found->second.group;
    if (!batches_.empty() && batches_.back().group == group && same(batches_.back().scissor, scissor)) {
        batches_.back().count += count;
        return;
    }
    batches_.push_back({.group = group, .scissor = scissor, .first = first, .count = count});
}

void UiRenderInterface::RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                                       Rml::TextureHandle texture) {
    append(geometries_.at(geometry), translation, texture, nullptr);
}

void UiRenderInterface::ReleaseGeometry(Rml::CompiledGeometryHandle geometry) {
    geometries_.erase(geometry);  // already copied into the frame, so safe at any time
}

Rml::TextureHandle UiRenderInterface::LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) {
    const UiImage* image = images_(source);
    if (image == nullptr) {
        return 0;
    }
    std::vector<std::uint8_t> bytes = image->rgba;
    to_texture_bytes(bytes);
    dimensions = {static_cast<int>(image->width), static_cast<int>(image->height)};
    return add_texture(bytes, image->width, image->height);
}

Rml::TextureHandle UiRenderInterface::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i dimensions) {
    std::vector<std::uint8_t> bytes(source.begin(), source.end());
    premultiplied_to_texture_bytes(bytes);
    return add_texture(bytes, static_cast<std::uint32_t>(dimensions.x), static_cast<std::uint32_t>(dimensions.y));
}

void UiRenderInterface::ReleaseTexture(Rml::TextureHandle texture) {
    if (const auto found = textures_.find(texture); found != textures_.end()) {
        // The device keeps the objects until the frame that may draw them has ended.
        device_.destroy(found->second.group);
        device_.destroy(found->second.texture);
        textures_.erase(found);
    }
}

void UiRenderInterface::EnableScissorRegion(bool enable) {
    scissor_enabled_ = enable;
}

void UiRenderInterface::SetScissorRegion(Rml::Rectanglei region) {
    scissor_ = region;
}

void UiRenderInterface::SetTransform(const Rml::Matrix4f* transform) {
    transform_ = transform != nullptr ? std::optional<Rml::Matrix4f>(*transform) : std::nullopt;
}

Rml::CompiledShaderHandle UiRenderInterface::CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) {
    const auto found = parameters.find("color_stop_list");
    if (name != "linear-gradient" || found == parameters.end()) {
        return 0;
    }
    std::vector<GradientStop> stops;
    for (const Rml::ColorStop& stop : found->second.GetReference<Rml::ColorStopList>()) {
        const Rml::Colourb color = stop.color.ToNonPremultiplied();
        stops.emplace_back(
            stop.position.number,
            engine_api::SrgbColor{static_cast<float>(color.red) / 255.0F, static_cast<float>(color.green) / 255.0F,
                                  static_cast<float>(color.blue) / 255.0F, static_cast<float>(color.alpha) / 255.0F});
    }
    UiImage strip = gradient_strip(stops, gradient_texels);
    if (strip.rgba.empty()) {
        return 0;
    }
    to_texture_bytes(strip.rgba);
    Gradient gradient;
    // Read by reference: Rml::Get converts through a template clang-analyzer rejects.
    const auto point = [&parameters](const char* key) {
        const auto value = parameters.find(key);
        return value != parameters.end() ? value->second.GetReference<Rml::Vector2f>() : Rml::Vector2f(0.0F);
    };
    gradient.start = point("p0");
    gradient.line = point("p1") - gradient.start;
    gradient.strip = add_texture(strip.rgba, strip.width, strip.height);
    const Rml::CompiledShaderHandle handle = next_handle_++;
    gradients_.emplace(handle, gradient);
    return handle;
}

void UiRenderInterface::RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry,
                                     Rml::Vector2f translation, Rml::TextureHandle /*texture*/) {
    if (const auto gradient = gradients_.find(shader); gradient != gradients_.end()) {
        append(geometries_.at(geometry), translation, gradient->second.strip, &gradient->second);
    }
}

void UiRenderInterface::ReleaseShader(Rml::CompiledShaderHandle shader) {
    if (const auto gradient = gradients_.find(shader); gradient != gradients_.end()) {
        ReleaseTexture(gradient->second.strip);
        gradients_.erase(gradient);
    }
}

}  // namespace retreat::engine_ui
