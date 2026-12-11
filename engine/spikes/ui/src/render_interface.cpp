#include "render_interface.hpp"

#include <RmlUi/Core/DecorationTypes.h>
#include <RmlUi/Core/Dictionary.h>
#include <RmlUi/Core/Log.h>
#include <RmlUi/Core/Variant.h>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include "ui_shaders_generated.hpp"

namespace retreat_spike_ui {
namespace {

using retreat_spike_render::BindGroupEntry;
using retreat_spike_render::BindingKind;
using retreat_spike_render::BufferId;
using retreat_spike_render::BufferUsage;
using retreat_spike_render::Draw;
using retreat_spike_render::ScissorRect;
using retreat_spike_render::TextureFormat;
using retreat_spike_render::TextureId;
using retreat_spike_render::VertexFormat;

constexpr std::string_view art_prefix = "art/";
constexpr std::size_t gradient_texels = 256;

template <typename T>
std::span<const std::byte> bytes_of(const std::vector<T>& values) {
    return std::as_bytes(std::span<const T>(values));
}

}  // namespace

UiRenderer::UiRenderer(retreat_spike_render::GpuDevice& device, std::uint32_t width, std::uint32_t height,
                       std::string asset_root)
    : device_(device), width_(width), height_(height), asset_root_(std::move(asset_root)) {
    retreat_spike_render::PipelineDesc desc;
    desc.shader = retreat_spike_render::ui_shader();
    desc.vertex_buffers = {
        {.stride = sizeof(Vertex),
         .attributes = {{.location = 0, .format = VertexFormat::Float32x4, .offset = offsetof(Vertex, position)},
                        {.location = 1, .format = VertexFormat::Unorm8x4, .offset = offsetof(Vertex, color)},
                        {.location = 2, .format = VertexFormat::Float32x2, .offset = offsetof(Vertex, uv)}}}};
    desc.bindings = {{.binding = 0, .kind = BindingKind::Uniform, .name = "frame"},
                     {.binding = 1, .kind = BindingKind::Texture, .name = "base_texture"},
                     {.binding = 2, .kind = BindingKind::Sampler, .name = "base_sampler"}};
    desc.depth = false;
    desc.blend_premultiplied = true;
    desc.cull_back_faces = false;
    pipeline_ = device_.create_pipeline(desc);

    const std::array<float, 4> viewport{static_cast<float>(width), static_cast<float>(height), 0.0F, 0.0F};
    frame_uniform_ = device_.create_buffer(BufferUsage::Uniform, std::as_bytes(std::span(viewport)));
    sampler_ = device_.create_sampler({.linear = true, .repeat = false});
    const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
    white_ = add_texture(white, 1, 1);
}

Rml::TextureHandle UiRenderer::add_texture(std::span<const std::uint8_t> rgba, std::uint32_t width,
                                           std::uint32_t height) {
    Texture texture;
    texture.texture =
        device_.create_texture({.width = width, .height = height, .format = TextureFormat::Rgba8Unorm}, rgba);
    const std::array<BindGroupEntry, 3> entries{BindGroupEntry{.binding = 0, .buffer = frame_uniform_},
                                                BindGroupEntry{.binding = 1, .texture = texture.texture},
                                                BindGroupEntry{.binding = 2, .sampler = sampler_}};
    texture.group = device_.create_bind_group(pipeline_, entries);
    const Rml::TextureHandle handle = next_handle_++;
    textures_.emplace(handle, texture);
    return handle;
}

UiRenderer::~UiRenderer() {
    const auto destroy = [this](const Texture& texture) {
        device_.destroy_bind_group(texture.group);
        device_.destroy_texture(texture.texture);
    };
    for (const auto& [handle, texture] : textures_) {
        destroy(texture);
    }
    for (const Texture& texture : released_) {
        destroy(texture);
    }
    for (const auto buffer : {frame_uniform_, vertex_buffer_, index_buffer_}) {
        if (buffer.id != 0) {
            device_.destroy_buffer(buffer);
        }
    }
}

void UiRenderer::begin_frame() {
    vertices_.clear();
    indices_.clear();
    batches_.clear();
    transform_.reset();
    scissor_enabled_ = false;
}

void UiRenderer::upload(BufferId& buffer, std::size_t& capacity, BufferUsage usage, std::span<const std::byte> data) {
    if (data.size() > capacity) {
        if (buffer.id != 0) {
            device_.destroy_buffer(buffer);
        }
        capacity = std::max(data.size(), capacity * 2);
        const std::vector<std::byte> zeroes(capacity);
        buffer = device_.create_buffer(usage, zeroes);
    }
    if (!data.empty()) {
        device_.write_buffer(buffer, data);
    }
}

void UiRenderer::end_frame(TextureId target, const std::array<float, 4>& clear) {
    upload(vertex_buffer_, vertex_capacity_, BufferUsage::Vertex, bytes_of(vertices_));
    upload(index_buffer_, index_capacity_, BufferUsage::Index, bytes_of(indices_));
    std::vector<Draw> draws;
    draws.reserve(batches_.size());
    for (const Batch& batch : batches_) {
        Draw draw;
        draw.pipeline = pipeline_;
        draw.bind_group = batch.group;
        draw.vertex_buffers = {vertex_buffer_};
        draw.index_buffer = index_buffer_;
        draw.first_index = batch.first_index;
        draw.index_count = batch.index_count;
        draw.scissor = batch.scissor;
        draws.push_back(std::move(draw));
    }
    retreat_spike_render::PassDesc pass{.color = target};
    std::ranges::copy(clear, std::begin(pass.clear_color));
    device_.render(pass, draws);
    // Only now: a texture released during this frame may still be drawn by it.
    for (const Texture& texture : released_) {
        device_.destroy_bind_group(texture.group);
        device_.destroy_texture(texture.texture);
    }
    released_.clear();
    stats_ = {.draws = static_cast<std::uint32_t>(draws.size()),
              .vertices = static_cast<std::uint32_t>(vertices_.size()),
              .indices = static_cast<std::uint32_t>(indices_.size())};
}

Rml::CompiledGeometryHandle UiRenderer::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                        Rml::Span<const int> indices) {
    const Rml::CompiledGeometryHandle handle = next_handle_++;
    geometries_.emplace(handle, Geometry{.vertices = vertices, .indices = indices});  // RmlUi keeps both until released
    return handle;
}

std::optional<ScissorRect> UiRenderer::current_scissor() const {
    if (!scissor_enabled_) {
        return ScissorRect{};
    }
    const int left = std::clamp(scissor_.Left(), 0, static_cast<int>(width_));
    const int top = std::clamp(scissor_.Top(), 0, static_cast<int>(height_));
    const int right = std::clamp(scissor_.Right(), 0, static_cast<int>(width_));
    const int bottom = std::clamp(scissor_.Bottom(), 0, static_cast<int>(height_));
    if (right <= left || bottom <= top) {
        return std::nullopt;  // nothing is visible
    }
    return ScissorRect{.x = static_cast<std::uint32_t>(left),
                       .y = static_cast<std::uint32_t>(top),
                       .width = static_cast<std::uint32_t>(right - left),
                       .height = static_cast<std::uint32_t>(bottom - top)};
}

void UiRenderer::append(const Geometry& geometry, Rml::Vector2f translation, Rml::TextureHandle texture,
                        const Gradient* gradient) {
    const std::optional<ScissorRect> scissor = current_scissor();
    if (!scissor) {
        return;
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
            const float length_squared = gradient->line.SquaredMagnitude();
            const float along = length_squared > 0.0F
                                    ? (in.position - gradient->start).DotProduct(gradient->line) / length_squared
                                    : 0.0F;
            // Texel centers: 0 and 1 land on the first and last stop's colour.
            out.uv[0] = (along * static_cast<float>(gradient_texels - 1) + 0.5F) / static_cast<float>(gradient_texels);
            out.uv[1] = 0.5F;
        }
        vertices_.push_back(out);
    }
    const auto first_index = static_cast<std::uint32_t>(indices_.size());
    for (const int index : geometry.indices) {
        indices_.push_back(base + static_cast<std::uint32_t>(index));
    }
    const auto count = static_cast<std::uint32_t>(geometry.indices.size());
    const retreat_spike_render::BindGroupId group = found->second.group;
    if (!batches_.empty()) {
        Batch& last = batches_.back();
        if (last.group.id == group.id && last.scissor.x == scissor->x && last.scissor.y == scissor->y &&
            last.scissor.width == scissor->width && last.scissor.height == scissor->height) {
            last.index_count += count;
            return;
        }
    }
    batches_.push_back({.group = group, .scissor = *scissor, .first_index = first_index, .index_count = count});
}

void UiRenderer::RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                                Rml::TextureHandle texture) {
    append(geometries_.at(geometry), translation, texture, nullptr);
}

void UiRenderer::ReleaseGeometry(Rml::CompiledGeometryHandle geometry) {
    geometries_.erase(geometry);  // already copied into the batch, so safe at any time
}

Rml::TextureHandle UiRenderer::LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) {
    const std::size_t art = source.rfind(art_prefix);
    if (art == Rml::String::npos) {
        Rml::Log::Message(Rml::Log::LT_ERROR, "image `%s` is not under art/", source.c_str());
        return 0;
    }
    const std::string path = asset_root_ + "/ui/" + source.substr(art + art_prefix.size());
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(path.c_str(), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        Rml::Log::Message(Rml::Log::LT_ERROR, "cannot read image `%s`", path.c_str());
        return 0;
    }
    std::vector<std::uint8_t> rgba(pixels, pixels + std::size_t{4} * static_cast<std::size_t>(width * height));
    stbi_image_free(pixels);
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            rgba[i + channel] = static_cast<std::uint8_t>((rgba[i + channel] * rgba[i + 3] + 127) / 255);
        }
    }
    dimensions = {width, height};
    return add_texture(rgba, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
}

Rml::TextureHandle UiRenderer::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i dimensions) {
    return add_texture({source.data(), source.size()}, static_cast<std::uint32_t>(dimensions.x),
                       static_cast<std::uint32_t>(dimensions.y));
}

void UiRenderer::ReleaseTexture(Rml::TextureHandle texture) {
    if (const auto found = textures_.find(texture); found != textures_.end()) {
        released_.push_back(found->second);
        textures_.erase(found);
    }
}

void UiRenderer::EnableScissorRegion(bool enable) {
    scissor_enabled_ = enable;
}

void UiRenderer::SetScissorRegion(Rml::Rectanglei region) {
    scissor_ = region;
}

void UiRenderer::EnableClipMask(bool enable) {
    if (enable) {
        // Needs a stencil attachment: RmlUi asks for it for clipped, transformed or rounded content.
        Rml::Log::Message(Rml::Log::LT_WARNING, "clip masks are not implemented");
    }
}

void UiRenderer::SetTransform(const Rml::Matrix4f* transform) {
    transform_ = transform != nullptr ? std::optional<Rml::Matrix4f>(*transform) : std::nullopt;
}

Rml::CompiledShaderHandle UiRenderer::CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) {
    if (name != "linear-gradient") {
        Rml::Log::Message(Rml::Log::LT_WARNING, "shader `%s` is not implemented", name.c_str());
        return 0;
    }
    const auto found = parameters.find("color_stop_list");
    if (found == parameters.end()) {
        return 0;
    }
    const auto& stops = found->second.GetReference<Rml::ColorStopList>();
    if (stops.empty()) {
        return 0;
    }
    std::vector<std::uint8_t> strip(gradient_texels * 4);
    for (std::size_t texel = 0; texel < gradient_texels; ++texel) {
        const float at = static_cast<float>(texel) / static_cast<float>(gradient_texels - 1);
        std::size_t next = 0;
        while (next < stops.size() && stops[next].position.number < at) {
            ++next;
        }
        const Rml::ColorStop& after = stops[std::min(next, stops.size() - 1)];
        const Rml::ColorStop& before = stops[next == 0 ? 0 : next - 1];
        const float span = after.position.number - before.position.number;
        const float mix = span > 0.0F ? std::clamp((at - before.position.number) / span, 0.0F, 1.0F) : 1.0F;
        const auto channel = [mix](std::uint8_t a, std::uint8_t b) {
            return static_cast<std::uint8_t>(
                std::lround(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * mix));
        };
        strip[texel * 4] = channel(before.color.red, after.color.red);
        strip[texel * 4 + 1] = channel(before.color.green, after.color.green);
        strip[texel * 4 + 2] = channel(before.color.blue, after.color.blue);
        strip[texel * 4 + 3] = channel(before.color.alpha, after.color.alpha);
    }
    Gradient gradient;
    gradient.start = Rml::Get(parameters, "p0", Rml::Vector2f(0.0F));
    gradient.line = Rml::Get(parameters, "p1", Rml::Vector2f(0.0F)) - gradient.start;
    gradient.strip = add_texture(strip, static_cast<std::uint32_t>(gradient_texels), 1);
    const Rml::CompiledShaderHandle handle = next_handle_++;
    gradients_.emplace(handle, gradient);
    return handle;
}

void UiRenderer::RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry,
                              Rml::Vector2f translation, Rml::TextureHandle /*texture*/) {
    if (const auto gradient = gradients_.find(shader); gradient != gradients_.end()) {
        append(geometries_.at(geometry), translation, gradient->second.strip, &gradient->second);
    }
}

void UiRenderer::ReleaseShader(Rml::CompiledShaderHandle shader) {
    if (const auto gradient = gradients_.find(shader); gradient != gradients_.end()) {
        ReleaseTexture(gradient->second.strip);
        gradients_.erase(gradient);
    }
}

}  // namespace retreat_spike_ui
