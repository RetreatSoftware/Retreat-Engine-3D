// The WebGPU backend: Dawn natively, emdawnwebgpu in the browser, one code through webgpu.h.
// Vectors are indexed by the handle's slot; the front (gpu_device.cpp) has validated every call.
#include <webgpu/webgpu.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <format>
#include <mutex>
#include <utility>
#include <vector>

#include "backend.hpp"
#include "gpu_shaders_generated.hpp"
#ifndef __EMSCRIPTEN__
#include "software_adapter.hpp"
#endif

namespace retreat::engine_gpu {
namespace {

constexpr std::uint32_t bytes_per_pixel = 4;
constexpr std::uint32_t row_alignment = 256;  // required for texture to buffer copies

WGPUStringView view_of(const std::string& text) {
    return {.data = text.data(), .length = text.size()};
}

std::string string_of(WGPUStringView view) {
    if (view.data == nullptr) {
        return {};
    }
    return view.length == WGPU_STRLEN ? std::string(view.data) : std::string(view.data, view.length);
}

WGPUTextureFormat format_of(TextureFormat format) {
    switch (format) {
        case TextureFormat::Rgba8Unorm:
            return WGPUTextureFormat_RGBA8Unorm;
        case TextureFormat::Rgba8UnormSrgb:
            return WGPUTextureFormat_RGBA8UnormSrgb;
        case TextureFormat::Depth24Plus:
            return WGPUTextureFormat_Depth24Plus;
        case TextureFormat::Depth32Float:
            return WGPUTextureFormat_Depth32Float;
    }
    return WGPUTextureFormat_Undefined;
}

WGPUVertexFormat format_of(VertexFormat format) {
    switch (format) {
        case VertexFormat::Float32x2:
            return WGPUVertexFormat_Float32x2;
        case VertexFormat::Float32x3:
            return WGPUVertexFormat_Float32x3;
        case VertexFormat::Float32x4:
            return WGPUVertexFormat_Float32x4;
        case VertexFormat::Unorm8x4:
            return WGPUVertexFormat_Unorm8x4;
        case VertexFormat::Uint8x4:
            return WGPUVertexFormat_Uint8x4;
    }
    return WGPUVertexFormat_Float32x3;
}

WGPUCompareFunction compare_of(CompareFunction compare) {
    switch (compare) {
        case CompareFunction::Always:
            return WGPUCompareFunction_Always;
        case CompareFunction::Less:
            return WGPUCompareFunction_Less;
        case CompareFunction::LessEqual:
            return WGPUCompareFunction_LessEqual;
        case CompareFunction::Greater:
            return WGPUCompareFunction_Greater;
        case CompareFunction::GreaterEqual:
            return WGPUCompareFunction_GreaterEqual;
    }
    return WGPUCompareFunction_Always;
}

WGPUAddressMode address_of(AddressMode address) {
    switch (address) {
        case AddressMode::ClampToEdge:
            return WGPUAddressMode_ClampToEdge;
        case AddressMode::Repeat:
            return WGPUAddressMode_Repeat;
        case AddressMode::MirrorRepeat:
            return WGPUAddressMode_MirrorRepeat;
    }
    return WGPUAddressMode_ClampToEdge;
}

std::optional<WGPUBlendState> blend_of(BlendMode mode) {
    const auto state = [](WGPUBlendFactor source, WGPUBlendFactor destination) {
        const WGPUBlendComponent color{
            .operation = WGPUBlendOperation_Add, .srcFactor = source, .dstFactor = destination};
        const WGPUBlendComponent alpha{
            .operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = destination};
        return WGPUBlendState{.color = color, .alpha = alpha};
    };
    switch (mode) {
        case BlendMode::Opaque:
            return std::nullopt;
        case BlendMode::Alpha:
            return state(WGPUBlendFactor_SrcAlpha, WGPUBlendFactor_OneMinusSrcAlpha);
        case BlendMode::AlphaPremultiplied:
            return state(WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha);
        case BlendMode::Additive:
            return state(WGPUBlendFactor_SrcAlpha, WGPUBlendFactor_One);
    }
    return std::nullopt;
}

/// Shared with the callbacks, which can outlive a call.
// The device-lost callback may run on a driver thread.
struct ErrorLog {
    void add(const std::string& message) {
        const std::scoped_lock lock(mutex_);
        if (first_.empty()) {
            first_ = message;
        }
    }
    [[nodiscard]] std::string first() const {
        const std::scoped_lock lock(mutex_);
        return first_;
    }

private:
    mutable std::mutex mutex_;
    std::string first_;
};

/// The vector element of a slot, growing the vector on demand.
template <typename T>
T& at_slot(std::vector<T>& items, std::uint32_t slot) {
    if (slot >= items.size()) {
        items.resize(std::size_t{slot} + 1);
    }
    return items[slot];
}

struct Texture {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;        // every mip level, for sampling
    WGPUTextureView attachment = nullptr;  // level 0, for rendering
    TextureDesc desc{};
};

struct Layout {
    WGPUBindGroupLayout layout = nullptr;
    BindGroupLayoutDesc desc{};
};

/// What the callbacks of one checked pipeline fill in; they can run after the pipeline was destroyed.
struct PipelineCheck {
    bool compiled = false;
    bool built = false;
    bool abandoned = false;
    WGPURenderPipeline pipeline = nullptr;
    std::string compile_errors;
    std::string build_error;
};

struct Pipeline {
    WGPURenderPipeline pipeline = nullptr;
    std::vector<std::uint32_t> dynamic;  // per group: 1 when the layout has a dynamic binding
    std::uint32_t groups = 0;
    std::uint32_t vertex_buffers = 0;
    std::shared_ptr<PipelineCheck> check{};
};

struct PresentState {
    WGPURenderPipeline pipeline = nullptr;
    WGPUSampler sampler = nullptr;
    WGPUBuffer flip = nullptr;
};

class WebGpuBackend final : public GpuBackend {
public:
    WebGpuBackend(WGPUInstance instance, WGPUAdapter adapter, WGPUDevice device, std::shared_ptr<ErrorLog> errors,
                  std::uint32_t read_timeout_ms)
        : read_timeout_ms_(read_timeout_ms),
          instance_(instance),
          adapter_(adapter),
          device_(device),
          queue_(wgpuDeviceGetQueue(device)),
          errors_(std::move(errors)) {}
    WebGpuBackend(const WebGpuBackend&) = delete;
    WebGpuBackend& operator=(const WebGpuBackend&) = delete;
    WebGpuBackend(WebGpuBackend&&) = delete;
    WebGpuBackend& operator=(WebGpuBackend&&) = delete;

    ~WebGpuBackend() override {
        for (std::uint32_t i = 0; i < groups_.size(); ++i) {
            release_bind_group(i);
        }
        for (std::uint32_t i = 0; i < pipelines_.size(); ++i) {
            release_pipeline(i);
        }
        for (std::uint32_t i = 0; i < layouts_.size(); ++i) {
            release_layout(i);
        }
        for (std::uint32_t i = 0; i < samplers_.size(); ++i) {
            release_sampler(i);
        }
        for (std::uint32_t i = 0; i < textures_.size(); ++i) {
            release_texture(i);
        }
        for (std::uint32_t i = 0; i < buffers_.size(); ++i) {
            release_buffer(i);
        }
        if (present_.pipeline != nullptr) {
            wgpuRenderPipelineRelease(present_.pipeline);
            wgpuSamplerRelease(present_.sampler);
            wgpuBufferRelease(present_.flip);
        }
        if (surface_ != nullptr) {
            wgpuSurfaceRelease(surface_);
        }
        wgpuQueueRelease(queue_);
        wgpuDeviceRelease(device_);
        wgpuAdapterRelease(adapter_);
        wgpuInstanceRelease(instance_);
    }

    void set_surface(WGPUSurface surface, std::uint32_t width, std::uint32_t height) {
        surface_ = surface;
        WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
        wgpuSurfaceGetCapabilities(surface_, adapter_, &capabilities);
        for (std::size_t i = 0; i < capabilities.formatCount; ++i) {
            const WGPUTextureFormat format = capabilities.formats[i];
            // Not an sRGB format: present.wgsl encodes, once.
            if (format == WGPUTextureFormat_BGRA8Unorm || format == WGPUTextureFormat_RGBA8Unorm) {
                surface_format_ = format;
                break;
            }
        }
        wgpuSurfaceCapabilitiesFreeMembers(capabilities);
        resize_surface(width, height);
    }

    [[nodiscard]] BackendKind kind() const override {
        return BackendKind::WebGpu;
    }

    [[nodiscard]] std::string adapter_name() const override {
        WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
        if (wgpuAdapterGetInfo(adapter_, &info) != WGPUStatus_Success) {
            return "unknown adapter";
        }
        std::string name =
            string_of(info.vendor) + " " + string_of(info.device) + " (" + string_of(info.description) + ")";
        wgpuAdapterInfoFreeMembers(info);
        return name;
    }

    void create_buffer(std::uint32_t slot, BufferUsage usage, std::size_t size) override {
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = size;
        desc.usage = WGPUBufferUsage_CopyDst;
        desc.usage |= usage == BufferUsage::Uniform ? WGPUBufferUsage_Uniform
                      : usage == BufferUsage::Index ? WGPUBufferUsage_Index
                                                    : WGPUBufferUsage_Vertex;
        at_slot(buffers_, slot) = wgpuDeviceCreateBuffer(device_, &desc);
    }

    void write_buffer(std::uint32_t slot, std::span<const std::byte> data, std::size_t offset) override {
        const std::size_t padded = (data.size() + 3U) & ~std::size_t{3U};  // writes need 4
        if (padded == data.size()) {
            wgpuQueueWriteBuffer(queue_, buffers_[slot], offset, data.data(), data.size());
            return;
        }
        std::vector<std::byte> bytes(data.begin(), data.end());
        bytes.resize(padded);
        wgpuQueueWriteBuffer(queue_, buffers_[slot], offset, bytes.data(), bytes.size());
    }

    void create_texture(std::uint32_t slot, const TextureDesc& desc) override {
        WGPUTextureDescriptor texture_desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        texture_desc.size = {.width = desc.width, .height = desc.height, .depthOrArrayLayers = 1};
        texture_desc.format = format_of(desc.format);
        texture_desc.mipLevelCount = desc.mip_levels;
        texture_desc.sampleCount = desc.samples;
        texture_desc.usage = WGPUTextureUsage_None;
        if (desc.sampled) {
            texture_desc.usage |= WGPUTextureUsage_TextureBinding;
            if (!is_depth_format(desc.format)) {
                texture_desc.usage |= WGPUTextureUsage_CopyDst;
            }
        }
        if (desc.render_target) {
            texture_desc.usage |= WGPUTextureUsage_RenderAttachment;
            if (desc.samples == 1 && !is_depth_format(desc.format)) {
                texture_desc.usage |= WGPUTextureUsage_CopySrc;
            }
        }
        Texture texture;
        texture.desc = desc;
        texture.texture = wgpuDeviceCreateTexture(device_, &texture_desc);
        texture.view = wgpuTextureCreateView(texture.texture, nullptr);
        WGPUTextureViewDescriptor level = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        level.mipLevelCount = 1;
        texture.attachment = wgpuTextureCreateView(texture.texture, &level);
        at_slot(textures_, slot) = texture;
    }

    void write_texture(std::uint32_t slot, std::uint32_t level, std::uint32_t width, std::uint32_t height,
                       std::span<const std::uint8_t> rgba) override {
        WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        destination.texture = textures_[slot].texture;
        destination.mipLevel = level;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = width * bytes_per_pixel;
        layout.rowsPerImage = height;
        const WGPUExtent3D size{.width = width, .height = height, .depthOrArrayLayers = 1};
        wgpuQueueWriteTexture(queue_, &destination, rgba.data(), rgba.size(), &layout, &size);
    }

    void create_sampler(std::uint32_t slot, const SamplerDesc& desc) override {
        WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
        const auto filter = desc.filter == Filter::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
        sampler.magFilter = filter;
        sampler.minFilter = filter;
        sampler.mipmapFilter =
            desc.mip_filter == Filter::Linear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
        sampler.addressModeU = address_of(desc.address);
        sampler.addressModeV = address_of(desc.address_v.value_or(desc.address));
        sampler.maxAnisotropy = desc.max_anisotropy;
        if (desc.compare) {
            sampler.compare = compare_of(*desc.compare);
        }
        at_slot(samplers_, slot) = wgpuDeviceCreateSampler(device_, &sampler);
    }

    void create_layout(std::uint32_t slot, const BindGroupLayoutDesc& desc) override {
        std::vector<WGPUBindGroupLayoutEntry> entries;
        for (const BindingDesc& binding : desc.bindings) {
            WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            entry.binding = binding.binding;
            entry.visibility = binding.stages == ShaderStages::Vertex ? WGPUShaderStage_Vertex
                               : binding.stages == ShaderStages::Fragment
                                   ? WGPUShaderStage_Fragment
                                   : WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
            switch (binding.type) {
                case BindingType::Uniform:
                    entry.buffer.type = WGPUBufferBindingType_Uniform;
                    entry.buffer.hasDynamicOffset = binding.dynamic_offset ? 1 : 0;
                    entry.buffer.minBindingSize = binding.size;
                    break;
                case BindingType::Texture:
                case BindingType::DepthTexture:
                    entry.texture.sampleType = binding.type == BindingType::DepthTexture ? WGPUTextureSampleType_Depth
                                                                                         : WGPUTextureSampleType_Float;
                    entry.texture.viewDimension = WGPUTextureViewDimension_2D;
                    break;
                case BindingType::Sampler:
                case BindingType::ComparisonSampler:
                    entry.sampler.type = binding.type == BindingType::ComparisonSampler
                                             ? WGPUSamplerBindingType_Comparison
                                             : WGPUSamplerBindingType_Filtering;
                    break;
            }
            entries.push_back(entry);
        }
        WGPUBindGroupLayoutDescriptor layout = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        layout.entryCount = entries.size();
        layout.entries = entries.data();
        at_slot(layouts_, slot) = {.layout = wgpuDeviceCreateBindGroupLayout(device_, &layout), .desc = desc};
    }

    void create_bind_group(std::uint32_t slot, std::uint32_t layout_slot,
                           std::span<const BindGroupEntry> entries) override {
        const Layout& layout = layouts_[layout_slot];
        std::vector<WGPUBindGroupEntry> out;
        for (const BindGroupEntry& entry : entries) {
            const auto binding = std::ranges::find(layout.desc.bindings, entry.binding, &BindingDesc::binding);
            WGPUBindGroupEntry item = WGPU_BIND_GROUP_ENTRY_INIT;
            item.binding = entry.binding;
            switch (binding->type) {
                case BindingType::Uniform:
                    item.buffer = buffers_[entry.buffer.index];
                    item.offset = entry.buffer_offset;
                    item.size = binding->size;
                    break;
                case BindingType::Texture:
                case BindingType::DepthTexture:
                    item.textureView = textures_[entry.texture.index].view;
                    break;
                case BindingType::Sampler:
                case BindingType::ComparisonSampler:
                    item.sampler = samplers_[entry.sampler.index];
                    break;
            }
            out.push_back(item);
        }
        WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout = layout.layout;
        desc.entryCount = out.size();
        desc.entries = out.data();
        at_slot(groups_, slot) = wgpuDeviceCreateBindGroup(device_, &desc);
    }

    void create_pipeline(std::uint32_t slot, const PipelineDesc& desc) override {
        make_pipeline(slot, desc, nullptr);
    }

    void create_checked_pipeline(std::uint32_t slot, const PipelineDesc& desc) override {
        make_pipeline(slot, desc, std::make_shared<PipelineCheck>());
    }

    [[nodiscard]] PipelineStatus pipeline_status(std::uint32_t slot) override {
        Pipeline& pipeline = pipelines_[slot];
        // Ready ones are asked about on every draw: no events are processed for them.
        if (pipeline.check == nullptr || pipeline.pipeline != nullptr) {
            return {};
        }
#ifndef __EMSCRIPTEN__
        wgpuInstanceProcessEvents(instance_);
#endif
        PipelineCheck& check = *pipeline.check;
        if (!check.compiled || !check.built) {
            return {.state = PipelineState::Pending};
        }
        if (check.pipeline != nullptr) {
            pipeline.pipeline = std::exchange(check.pipeline, nullptr);
        }
        if (pipeline.pipeline != nullptr) {
            return {};
        }
        return {.state = PipelineState::Failed,
                .message = check.compile_errors.empty() ? check.build_error : check.compile_errors};
    }

    /// `check` null: a shader the engine vouches for, whose errors go to the device's log.
    void make_pipeline(std::uint32_t slot, const PipelineDesc& desc, const std::shared_ptr<PipelineCheck>& check) {
        std::vector<WGPUBindGroupLayout> group_layouts;
        Pipeline out;
        for (const BindGroupLayoutId id : desc.layouts) {
            const Layout& layout = layouts_[id.index];
            group_layouts.push_back(layout.layout);
            out.dynamic.push_back(std::ranges::any_of(layout.desc.bindings, &BindingDesc::dynamic_offset) ? 1U : 0U);
        }
        out.groups = static_cast<std::uint32_t>(group_layouts.size());
        out.vertex_buffers = static_cast<std::uint32_t>(desc.vertex_buffers.size());
        WGPUPipelineLayoutDescriptor layout_desc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layout_desc.bindGroupLayoutCount = group_layouts.size();
        layout_desc.bindGroupLayouts = group_layouts.data();
        WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(device_, &layout_desc);

        std::vector<std::vector<WGPUVertexAttribute>> attributes(desc.vertex_buffers.size());
        std::vector<WGPUVertexBufferLayout> buffers;
        buffers.reserve(desc.vertex_buffers.size());
        for (std::size_t i = 0; i < desc.vertex_buffers.size(); ++i) {
            const VertexBufferLayout& buffer = desc.vertex_buffers[i];
            for (const VertexAttribute& attribute : buffer.attributes) {
                WGPUVertexAttribute item = WGPU_VERTEX_ATTRIBUTE_INIT;
                item.format = format_of(attribute.format);
                item.offset = attribute.offset;
                item.shaderLocation = attribute.location;
                attributes[i].push_back(item);
            }
            WGPUVertexBufferLayout item = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
            item.arrayStride = buffer.stride;
            item.stepMode = buffer.per_instance ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex;
            item.attributeCount = attributes[i].size();
            item.attributes = attributes[i].data();
            buffers.push_back(item);
        }
        std::vector<WGPUTextureFormat> formats;
        formats.reserve(desc.color_formats.size());
        for (const TextureFormat format : desc.color_formats) {
            formats.push_back(format_of(format));
        }
        out.check = check;
        out.pipeline = build_pipeline(desc.shader, layout, buffers, formats, desc, check);
        wgpuPipelineLayoutRelease(layout);
        at_slot(pipelines_, slot) = std::move(out);
    }

    void release_buffer(std::uint32_t slot) override {
        // Releasing drops our reference; submitted work keeps what it uses (unlike wgpu*Destroy).
        if (slot < buffers_.size() && buffers_[slot] != nullptr) {
            wgpuBufferRelease(std::exchange(buffers_[slot], nullptr));
        }
    }
    void release_texture(std::uint32_t slot) override {
        if (slot < textures_.size() && textures_[slot].texture != nullptr) {
            wgpuTextureViewRelease(std::exchange(textures_[slot].view, nullptr));
            wgpuTextureViewRelease(std::exchange(textures_[slot].attachment, nullptr));
            wgpuTextureRelease(std::exchange(textures_[slot].texture, nullptr));
        }
    }
    void release_sampler(std::uint32_t slot) override {
        if (slot < samplers_.size() && samplers_[slot] != nullptr) {
            wgpuSamplerRelease(std::exchange(samplers_[slot], nullptr));
        }
    }
    void release_layout(std::uint32_t slot) override {
        if (slot < layouts_.size() && layouts_[slot].layout != nullptr) {
            wgpuBindGroupLayoutRelease(std::exchange(layouts_[slot].layout, nullptr));
        }
    }
    void release_bind_group(std::uint32_t slot) override {
        if (slot < groups_.size() && groups_[slot] != nullptr) {
            wgpuBindGroupRelease(std::exchange(groups_[slot], nullptr));
        }
    }
    void release_pipeline(std::uint32_t slot) override {
        if (slot >= pipelines_.size()) {
            return;
        }
        if (const auto check = std::exchange(pipelines_[slot].check, nullptr)) {
            check->abandoned = true;
            if (check->pipeline != nullptr) {
                wgpuRenderPipelineRelease(std::exchange(check->pipeline, nullptr));
            }
        }
        if (pipelines_[slot].pipeline != nullptr) {
            wgpuRenderPipelineRelease(std::exchange(pipelines_[slot].pipeline, nullptr));
        }
    }

    void render(const PassDesc& pass, std::span<const Draw> draws) override {
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        std::vector<WGPURenderPassColorAttachment> colors;
        for (const ColorAttachment& attachment : pass.colors) {
            WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.view = textures_[attachment.texture.index].attachment;
            if (attachment.resolve) {
                color.resolveTarget = textures_[attachment.resolve.index].attachment;
            }
            color.loadOp = attachment.load == LoadOp::Clear ? WGPULoadOp_Clear : WGPULoadOp_Load;
            color.storeOp = WGPUStoreOp_Store;
            color.clearValue = {
                .r = attachment.clear[0], .g = attachment.clear[1], .b = attachment.clear[2], .a = attachment.clear[3]};
            colors.push_back(color);
        }
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        if (pass.depth) {
            depth.view = textures_[pass.depth->texture.index].attachment;
            depth.depthLoadOp = pass.depth->load == LoadOp::Clear ? WGPULoadOp_Clear : WGPULoadOp_Load;
            depth.depthStoreOp = WGPUStoreOp_Store;
            depth.depthClearValue = pass.depth->clear;
        }
        WGPURenderPassDescriptor pass_desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount = colors.size();
        pass_desc.colorAttachments = colors.data();
        pass_desc.depthStencilAttachment = pass.depth ? &depth : nullptr;
        WGPURenderPassEncoder encoded = wgpuCommandEncoderBeginRenderPass(encoder, &pass_desc);
        TextureId first{};
        if (!pass.colors.empty()) {
            first = pass.colors.front().texture;
        } else if (pass.depth) {
            first = pass.depth->texture;
        }
        const TextureDesc& target = textures_[first.index].desc;
        if (pass.viewport) {
            const Rect& v = *pass.viewport;
            wgpuRenderPassEncoderSetViewport(encoded, static_cast<float>(v.x), static_cast<float>(v.y),
                                             static_cast<float>(v.width), static_cast<float>(v.height), 0.0F, 1.0F);
        }
        for (const Draw& draw : draws) {
            encode(encoded, draw, target);
        }
        wgpuRenderPassEncoderEnd(encoded);
        wgpuRenderPassEncoderRelease(encoded);
        submit(encoder);
    }

    void end_frame() override {
#ifndef __EMSCRIPTEN__
        wgpuInstanceProcessEvents(instance_);
#endif
        if (reconfigure_) {
            reconfigure_ = false;
            resize_surface(surface_width_, surface_height_);
        }
    }

    [[nodiscard]] bool has_surface() const override {
        return surface_ != nullptr;
    }

    void resize_surface(std::uint32_t width, std::uint32_t height) override {
        if (surface_ == nullptr) {
            return;
        }
        surface_width_ = width;
        surface_height_ = height;
        WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
        config.device = device_;
        config.format = surface_format_;
        config.usage = WGPUTextureUsage_RenderAttachment;
        config.width = width;
        config.height = height;
        config.presentMode = WGPUPresentMode_Fifo;
        wgpuSurfaceConfigure(surface_, &config);
    }

    void present(std::uint32_t texture_slot) override {
        WGPUSurfaceTexture target = WGPU_SURFACE_TEXTURE_INIT;
        wgpuSurfaceGetCurrentTexture(surface_, &target);
        if (target.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
            target.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
            // Outdated or lost (the window changed, the GPU was reset): configure again and skip this frame.
            if (target.texture != nullptr) {
                wgpuTextureRelease(target.texture);
            }
            resize_surface(surface_width_, surface_height_);
            // One skipped frame is a resize; a second of them is a surface that never comes back.
            if (++failed_presents_ == 60) {
                errors_->add("the window surface could not be acquired for 60 frames in a row");
            }
            return;
        }
        failed_presents_ = 0;
        const bool suboptimal = target.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
        if (present_.pipeline == nullptr) {
            create_present();
        }
        WGPUTextureView view = wgpuTextureCreateView(target.texture, nullptr);
        WGPUBindGroupLayout layout = wgpuRenderPipelineGetBindGroupLayout(present_.pipeline, 0);
        std::array<WGPUBindGroupEntry, 3> entries{WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
                                                  WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].binding = 0;
        entries[0].textureView = textures_[texture_slot].view;
        entries[1].binding = 1;
        entries[1].sampler = present_.sampler;
        entries[2].binding = 2;
        entries[2].buffer = present_.flip;
        entries[2].size = 16;
        WGPUBindGroupDescriptor group_desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        group_desc.layout = layout;
        group_desc.entryCount = entries.size();
        group_desc.entries = entries.data();
        WGPUBindGroup group = wgpuDeviceCreateBindGroup(device_, &group_desc);

        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor pass_desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount = 1;
        pass_desc.colorAttachments = &color;
        WGPURenderPassEncoder encoded = wgpuCommandEncoderBeginRenderPass(encoder, &pass_desc);
        wgpuRenderPassEncoderSetPipeline(encoded, present_.pipeline);
        wgpuRenderPassEncoderSetBindGroup(encoded, 0, group, 0, nullptr);
        wgpuRenderPassEncoderDraw(encoded, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(encoded);
        wgpuRenderPassEncoderRelease(encoded);
        submit(encoder);
#ifndef __EMSCRIPTEN__
        wgpuSurfacePresent(surface_);  // the browser presents when the frame callback returns
#endif
        wgpuBindGroupRelease(group);
        wgpuBindGroupLayoutRelease(layout);
        wgpuTextureViewRelease(view);
        wgpuTextureRelease(target.texture);
        reconfigure_ = suboptimal;
    }

    void read_pixels(std::uint32_t texture_slot, std::function<void(Pixels)> done) override {
        const Texture& source = textures_[texture_slot];
        const std::uint32_t width = source.desc.width;
        const std::uint32_t height = source.desc.height;
        const std::uint32_t row = (width * bytes_per_pixel + row_alignment - 1) / row_alignment * row_alignment;

        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = std::uint64_t{row} * height;
        desc.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
        WGPUBuffer buffer = wgpuDeviceCreateBuffer(device_, &desc);

        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = source.texture;
        WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer = buffer;
        to.layout.bytesPerRow = row;
        to.layout.rowsPerImage = height;
        const WGPUExtent3D size{.width = width, .height = height, .depthOrArrayLayers = 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &from, &to, &size);
        submit(encoder);

        struct Read {
            WGPUBuffer buffer;
            std::uint32_t width, height, row;
            // Emptied by whoever calls it first: the callback, or the time limit. So `done` runs exactly once.
            std::shared_ptr<std::function<void(Pixels)>> done;
            std::shared_ptr<ErrorLog> errors;
            // Held until the callback has run (`reads_in_flight`).
            std::shared_ptr<const bool> token;
        };
        const auto pending = std::make_shared<std::function<void(Pixels)>>(std::move(done));
        auto read = std::make_unique<Read>(Read{.buffer = buffer,
                                                .width = width,
                                                .height = height,
                                                .row = row,
                                                .done = pending,
                                                .errors = errors_,
                                                .token = read_token_});
        WGPUBufferMapCallbackInfo info = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
#ifdef __EMSCRIPTEN__
        info.mode = WGPUCallbackMode_AllowSpontaneous;
#else
        info.mode = WGPUCallbackMode_WaitAnyOnly;
#endif
        info.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void* data, void*) {
            const std::unique_ptr<Read> read_back(static_cast<Read*>(data));
            Pixels pixels;
            // Null when the buffer was unmapped (given up on) between the map's success and this call.
            const auto* mapped = status == WGPUMapAsyncStatus_Success
                                     ? static_cast<const std::uint8_t*>(
                                           wgpuBufferGetConstMappedRange(read_back->buffer, 0, WGPU_WHOLE_MAP_SIZE))
                                     : nullptr;
            if (mapped != nullptr) {
                pixels.width = read_back->width;
                pixels.height = read_back->height;
                pixels.rgba.resize(std::size_t{read_back->width} * read_back->height * bytes_per_pixel);
                const std::size_t packed = std::size_t{read_back->width} * bytes_per_pixel;
                for (std::uint32_t y = 0; y < read_back->height; ++y) {
                    std::memcpy(pixels.rgba.data() + y * packed, mapped + std::size_t{y} * read_back->row, packed);
                }
                wgpuBufferUnmap(read_back->buffer);
            } else {
                pixels.error = "readback failed: " + string_of(message);
            }
            wgpuBufferRelease(read_back->buffer);
            if (const auto call = std::exchange(*read_back->done, nullptr)) {
                if (!pixels.error.empty()) {
                    read_back->errors->add(pixels.error);
                }
                call(std::move(pixels));
            }
        };
        info.userdata1 = read.release();  // NOLINT: owned by the callback, which always runs once
        const WGPUFuture future = wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, desc.size, info);
#ifdef __EMSCRIPTEN__
        static_cast<void>(future);
#else
        // A hung GPU never calls back: give up, and tell whoever waits for the picture.
        if (!wait(future, read_timeout_ms_)) {
            if (const auto call = std::exchange(*pending, nullptr)) {
                Pixels late{.error = std::format("the GPU did not return the picture within {} ms", read_timeout_ms_)};
                errors_->add(late.error);  // like a failed read: the device's error says so, not only the picture
                call(std::move(late));
            }
            // Given up on, the map would stay pending and Dawn would run its callback while the device is torn down.
            // Unmapping aborts it, so this wait runs the callback now and never waits for the GPU.
            wgpuBufferUnmap(buffer);
            if (!wait(future, abort_timeout_ms)) {
                errors_->add("a readback given up on could not be aborted: its callback is still pending");
            }
        }
#endif
    }

    [[nodiscard]] std::string error() const override {
        return errors_->first();
    }

    [[nodiscard]] std::size_t reads_in_flight() const override {
        return static_cast<std::size_t>(read_token_.use_count() - 1);
    }

private:
    static WGPUCallbackMode check_callback_mode() {
#ifdef __EMSCRIPTEN__
        return WGPUCallbackMode_AllowSpontaneous;
#else
        return WGPUCallbackMode_AllowProcessEvents;
#endif
    }

    /// A shared_ptr on the heap for a callback's userdata; `take_check` takes it back, once.
    static void* give_check(const std::shared_ptr<PipelineCheck>& check) {
        return std::make_unique<std::shared_ptr<PipelineCheck>>(check).release();  // NOLINT: owned by the callback
    }
    static std::shared_ptr<PipelineCheck> take_check(void* data) {
        const std::unique_ptr<std::shared_ptr<PipelineCheck>> owned(static_cast<std::shared_ptr<PipelineCheck>*>(data));
        return *owned;
    }

    /// The module inside an error scope (so a broken shader does not fail the device), with its errors collected.
    WGPUShaderModule checked_module(const WGPUShaderModuleDescriptor& desc,
                                    const std::shared_ptr<PipelineCheck>& check) {
        wgpuDevicePushErrorScope(device_, WGPUErrorFilter_Validation);
        WGPUShaderModule module = wgpuDeviceCreateShaderModule(device_, &desc);
        WGPUPopErrorScopeCallbackInfo scope = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        scope.mode = check_callback_mode();
        scope.callback = [](WGPUPopErrorScopeStatus, WGPUErrorType, WGPUStringView, void*, void*) {};
        wgpuDevicePopErrorScope(device_, scope);

        WGPUCompilationInfoCallbackInfo info = WGPU_COMPILATION_INFO_CALLBACK_INFO_INIT;
        info.mode = check_callback_mode();
        info.callback = [](WGPUCompilationInfoRequestStatus status, const WGPUCompilationInfo* result, void* data,
                           void*) {
            const std::shared_ptr<PipelineCheck> found = take_check(data);
            found->compiled = true;
            if (status != WGPUCompilationInfoRequestStatus_Success || result == nullptr) {
                return;
            }
            for (const WGPUCompilationMessage& message : std::span(result->messages, result->messageCount)) {
                if (message.type == WGPUCompilationMessageType_Error) {
                    found->compile_errors +=
                        std::format("{}:{}: {}\n", message.lineNum, message.linePos, string_of(message.message));
                }
            }
        };
        info.userdata1 = give_check(check);
        wgpuShaderModuleGetCompilationInfo(module, info);
        return module;
    }

    void build_checked(const WGPURenderPipelineDescriptor& desc, const std::shared_ptr<PipelineCheck>& check) {
        WGPUCreateRenderPipelineAsyncCallbackInfo info = WGPU_CREATE_RENDER_PIPELINE_ASYNC_CALLBACK_INFO_INIT;
        info.mode = check_callback_mode();
        info.callback = [](WGPUCreatePipelineAsyncStatus status, WGPURenderPipeline pipeline, WGPUStringView message,
                           void* data, void*) {
            const std::shared_ptr<PipelineCheck> found = take_check(data);
            found->built = true;
            if (status != WGPUCreatePipelineAsyncStatus_Success) {
                found->build_error = string_of(message);
            } else if (found->abandoned) {
                wgpuRenderPipelineRelease(pipeline);
            } else {
                found->pipeline = pipeline;
            }
        };
        info.userdata1 = give_check(check);
        wgpuDeviceCreateRenderPipelineAsync(device_, &desc, info);
    }

    WGPURenderPipeline build_pipeline(const ShaderSource& shader, WGPUPipelineLayout layout,
                                      const std::vector<WGPUVertexBufferLayout>& buffers,
                                      const std::vector<WGPUTextureFormat>& formats, const PipelineDesc& desc,
                                      const std::shared_ptr<PipelineCheck>& check) {
        WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code = view_of(shader.wgsl);
        WGPUShaderModuleDescriptor module_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.nextInChain = &wgsl.chain;
        module_desc.label = view_of(shader.name);
        WGPUShaderModule module =
            check == nullptr ? wgpuDeviceCreateShaderModule(device_, &module_desc) : checked_module(module_desc, check);

        const std::optional<WGPUBlendState> blend = blend_of(desc.blend);
        std::vector<WGPUColorTargetState> targets;
        for (const WGPUTextureFormat format : formats) {
            WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
            target.format = format;
            target.blend = blend ? &*blend : nullptr;
            targets.push_back(target);
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module;
        fragment.entryPoint = {.data = "fs_main", .length = WGPU_STRLEN};
        fragment.targetCount = targets.size();
        fragment.targets = targets.data();

        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        if (desc.depth) {
            depth.format = format_of(desc.depth->format);
            depth.depthWriteEnabled = desc.depth->write ? WGPUOptionalBool_True : WGPUOptionalBool_False;
            depth.depthCompare = compare_of(desc.depth->compare);
            depth.depthBias = desc.depth->bias;
            depth.depthBiasSlopeScale = desc.depth->bias_slope;
        }

        WGPURenderPipelineDescriptor pipeline = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pipeline.label = view_of(shader.name);
        pipeline.layout = layout;
        pipeline.vertex.module = module;
        pipeline.vertex.entryPoint = {.data = "vs_main", .length = WGPU_STRLEN};
        pipeline.vertex.bufferCount = buffers.size();
        pipeline.vertex.buffers = buffers.data();
        pipeline.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        pipeline.primitive.frontFace = WGPUFrontFace_CCW;
        pipeline.primitive.cullMode = desc.cull == CullMode::None   ? WGPUCullMode_None
                                      : desc.cull == CullMode::Back ? WGPUCullMode_Back
                                                                    : WGPUCullMode_Front;
        pipeline.multisample.count = desc.samples;
        pipeline.depthStencil = desc.depth ? &depth : nullptr;
        pipeline.fragment = shader.has_fragment ? &fragment : nullptr;
        WGPURenderPipeline created = nullptr;
        if (check == nullptr) {
            created = wgpuDeviceCreateRenderPipeline(device_, &pipeline);
        } else {
            build_checked(pipeline, check);
        }
        wgpuShaderModuleRelease(module);
        return created;
    }

    void create_present() {
        PipelineDesc desc;
        desc.cull = CullMode::None;
        desc.shader = present_shader();
        present_.pipeline = build_pipeline(desc.shader, nullptr, {}, {surface_format_}, desc, nullptr);
        WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
        sampler.magFilter = WGPUFilterMode_Linear;
        sampler.minFilter = WGPUFilterMode_Linear;
        present_.sampler = wgpuDeviceCreateSampler(device_, &sampler);
        WGPUBufferDescriptor buffer = WGPU_BUFFER_DESCRIPTOR_INIT;
        buffer.size = 16;
        buffer.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        present_.flip = wgpuDeviceCreateBuffer(device_, &buffer);
        const std::array<float, 4> no_flip{};
        wgpuQueueWriteBuffer(queue_, present_.flip, 0, no_flip.data(), sizeof(no_flip));
    }

    void encode(WGPURenderPassEncoder encoded, const Draw& draw, const TextureDesc& target) {
        const Pipeline& pipeline = pipelines_[draw.pipeline.index];
        const Rect scissor = draw.scissor.value_or(Rect{.width = target.width, .height = target.height});
        wgpuRenderPassEncoderSetScissorRect(encoded, scissor.x, scissor.y, scissor.width, scissor.height);
        wgpuRenderPassEncoderSetPipeline(encoded, pipeline.pipeline);
        for (std::uint32_t group = 0; group < pipeline.groups; ++group) {
            wgpuRenderPassEncoderSetBindGroup(encoded, group, groups_[draw.groups[group].group.index],
                                              pipeline.dynamic[group], &draw.groups[group].dynamic_offset);
        }
        for (std::uint32_t slot = 0; slot < pipeline.vertex_buffers; ++slot) {
            const VertexSlot& vertex = draw.vertex_buffers[slot];
            wgpuRenderPassEncoderSetVertexBuffer(encoded, slot, buffers_[vertex.buffer.index], vertex.offset,
                                                 WGPU_WHOLE_SIZE);
        }
        if (draw.index_buffer) {
            wgpuRenderPassEncoderSetIndexBuffer(
                encoded, buffers_[draw.index_buffer.index],
                draw.index_format == IndexFormat::Uint16 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32, 0,
                WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDrawIndexed(encoded, draw.count, draw.instance_count, draw.first, 0, 0);
        } else {
            wgpuRenderPassEncoderDraw(encoded, draw.count, draw.instance_count, draw.first, 0);
        }
    }

    void submit(WGPUCommandEncoder encoder) {
        WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(queue_, 1, &commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
    }

#ifndef __EMSCRIPTEN__
    // An aborted map completes at once; this only bounds the wait.
    static constexpr std::uint32_t abort_timeout_ms = 1000;

    [[nodiscard]] bool wait(WGPUFuture future, std::uint32_t timeout_ms) {
        WGPUFutureWaitInfo info{.future = future, .completed = false};
        const std::uint64_t timeout_ns = std::uint64_t{timeout_ms} * 1'000'000ULL;
        return wgpuInstanceWaitAny(instance_, 1, &info, timeout_ns) == WGPUWaitStatus_Success;
    }
#endif

    // Native only: a browser never blocks on the GPU.
    [[maybe_unused]] std::uint32_t read_timeout_ms_;
    WGPUInstance instance_;
    WGPUAdapter adapter_;
    WGPUDevice device_;
    WGPUQueue queue_;
    WGPUSurface surface_ = nullptr;
    WGPUTextureFormat surface_format_ = WGPUTextureFormat_BGRA8Unorm;
    std::uint32_t surface_width_ = 0;
    std::uint32_t surface_height_ = 0;
    PresentState present_;
    std::shared_ptr<ErrorLog> errors_;
    std::shared_ptr<const bool> read_token_ = std::make_shared<const bool>(true);
    int failed_presents_ = 0;
    bool reconfigure_ = false;
    std::vector<WGPUBuffer> buffers_;
    std::vector<Texture> textures_;
    std::vector<WGPUSampler> samplers_;
    std::vector<Layout> layouts_;
    std::vector<WGPUBindGroup> groups_;
    std::vector<Pipeline> pipelines_;
};

struct Creation {
    DeviceRequest request;
    DeviceReady ready;
    WGPUInstance instance = nullptr;
    WGPUSurface surface = nullptr;
    WGPUAdapter adapter = nullptr;
    std::shared_ptr<ErrorLog> errors = std::make_shared<ErrorLog>();
    std::unique_ptr<WebGpuBackend> backend;
    std::string failure;
    bool finished = false;

    void finish() {
        finished = true;
        std::unique_ptr<GpuDevice> device;
        if (backend) {
            if (surface != nullptr) {
                backend->set_surface(surface, request.surface.width, request.surface.height);
            }
            device = std::make_unique<GpuDevice>(std::move(backend));
        } else {
            // Nothing owns these; a failed attempt must not leave them behind.
            if (surface != nullptr) {
                wgpuSurfaceRelease(std::exchange(surface, nullptr));
            }
            if (adapter != nullptr) {
                wgpuAdapterRelease(std::exchange(adapter, nullptr));
            }
            if (instance != nullptr) {
                wgpuInstanceRelease(std::exchange(instance, nullptr));
            }
        }
        std::exchange(ready, nullptr)(std::move(device), failure);
    }
};

WGPUSurface create_surface(WGPUInstance instance, const SurfaceTarget& target) {
    WGPUSurfaceDescriptor desc = WGPU_SURFACE_DESCRIPTOR_INIT;
#ifdef __EMSCRIPTEN__
    if (target.canvas_selector.empty()) {
        return nullptr;
    }
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector source = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    source.selector = view_of(target.canvas_selector);
#else
    if (target.native_window == nullptr) {
        return nullptr;
    }
    WGPUSurfaceSourceWindowsHWND source = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    source.hwnd = target.native_window;
    source.hinstance = target.native_instance;
#endif
    desc.nextInChain = &source.chain;
    return wgpuInstanceCreateSurface(instance, &desc);
}

void on_device_lost(WGPUDevice const* /*device*/, WGPUDeviceLostReason reason, WGPUStringView message, void* log,
                    void* /*unused*/) {
    // Destroyed: we released it ourselves.
    if (reason == WGPUDeviceLostReason_Destroyed || reason == WGPUDeviceLostReason_CallbackCancelled) {
        return;
    }
    static_cast<ErrorLog*>(log)->add(
        std::format("the GPU device was lost ({}): {}. The engine does not recover a lost device: restart the app "
                    "(reload the page)",
                    static_cast<int>(reason), string_of(message)));
}

void on_device(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* data, void*) {
    auto* creation = static_cast<Creation*>(data);
    if (creation->finished) {
        return;  // timed out
    }
    if (status == WGPURequestDeviceStatus_Success) {
        creation->backend = std::make_unique<WebGpuBackend>(creation->instance, creation->adapter, device,
                                                            creation->errors, creation->request.read_timeout_ms);
#ifdef __EMSCRIPTEN__
        // Only now: a surface claims the canvas, and a claimed canvas gives the WebGL2 fallback no context.
        creation->surface = create_surface(creation->instance, creation->request.surface);
#endif
    } else {
        creation->failure = "no WebGPU device: " + string_of(message);
    }
    creation->finish();
}

void on_adapter(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* data, void*) {
    auto* creation = static_cast<Creation*>(data);
    if (creation->finished) {
        return;
    }
    if (status != WGPURequestAdapterStatus_Success) {
        creation->failure = "no WebGPU adapter: " + string_of(message);
        creation->finish();
        return;
    }
    creation->adapter = adapter;
    WGPUDeviceDescriptor desc = WGPU_DEVICE_DESCRIPTOR_INIT;
    desc.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const*, WGPUErrorType, WGPUStringView text, void* log,
                                                   void*) { static_cast<ErrorLog*>(log)->add(string_of(text)); };
    desc.uncapturedErrorCallbackInfo.userdata1 = creation->errors.get();
    desc.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    desc.deviceLostCallbackInfo.callback = on_device_lost;
    desc.deviceLostCallbackInfo.userdata1 = creation->errors.get();
    WGPURequestDeviceCallbackInfo info = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    info.mode = WGPUCallbackMode_AllowSpontaneous;
    info.callback = on_device;
    info.userdata1 = creation;
    wgpuAdapterRequestDevice(adapter, &desc, info);
}

#ifndef __EMSCRIPTEN__
// Natively creation is synchronous: pump the events until it finished or the time is up.
void wait_for(Creation& creation) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(creation.request.timeout_ms);
    while (!creation.finished) {
        wgpuInstanceProcessEvents(creation.instance);
        if (!creation.finished && std::chrono::steady_clock::now() > deadline) {
            creation.failure = std::format("creating the GPU device took over {} ms (a hung or broken driver)",
                                           creation.request.timeout_ms);
            // The callbacks may still come: they see `finished` and do nothing. Leak the handles rather than release
            // them under a driver that is still working on them.
            creation.finished = true;
            std::exchange(creation.ready, nullptr)(nullptr, creation.failure);
        }
    }
}
#endif

}  // namespace

void create_webgpu_device(const DeviceRequest& request, DeviceReady ready) {
    // Lives until `finish` has run; the browser calls back after this function returns, and the error log the
    // device's callbacks write to lives in it.
    static std::vector<std::unique_ptr<Creation>> creations;
    Creation& creation = *creations.emplace_back(std::make_unique<Creation>());
    creation.request = request;
    creation.ready = std::move(ready);

#ifndef __EMSCRIPTEN__
    if (request.software) {
        const SoftwareAdapter software = create_software_adapter();
        creation.instance = software.instance;
        if (software.adapter == nullptr) {
            creation.failure = "this machine has no software adapter (WARP)";
            creation.finish();
            return;
        }
        creation.surface = create_surface(creation.instance, request.surface);
        on_adapter(WGPURequestAdapterStatus_Success, software.adapter, {.data = nullptr, .length = 0}, &creation,
                   nullptr);
        wait_for(creation);
        return;
    }
#endif

    WGPUInstanceDescriptor instance_desc = WGPU_INSTANCE_DESCRIPTOR_INIT;
#ifndef __EMSCRIPTEN__
    const WGPUInstanceFeatureName timed_wait = WGPUInstanceFeatureName_TimedWaitAny;
    instance_desc.requiredFeatureCount = 1;
    instance_desc.requiredFeatures = &timed_wait;
#endif
    creation.instance = wgpuCreateInstance(&instance_desc);
    if (creation.instance == nullptr) {
        creation.failure = "wgpuCreateInstance failed";
        creation.finish();
        return;
    }
#ifndef __EMSCRIPTEN__
    creation.surface = create_surface(creation.instance, request.surface);
#endif

    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.compatibleSurface = creation.surface;
    options.forceFallbackAdapter = request.software ? 1 : 0;  // the browser's fallback adapter
    options.powerPreference = WGPUPowerPreference_HighPerformance;
    WGPURequestAdapterCallbackInfo info = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
#ifdef __EMSCRIPTEN__
    info.mode = WGPUCallbackMode_AllowSpontaneous;
#else
    info.mode = WGPUCallbackMode_AllowProcessEvents;
    options.backendType = WGPUBackendType_D3D12;
#endif
    info.callback = on_adapter;
    info.userdata1 = &creation;
    wgpuInstanceRequestAdapter(creation.instance, &options, info);
#ifndef __EMSCRIPTEN__
    wait_for(creation);
#endif
}

}  // namespace retreat::engine_gpu
