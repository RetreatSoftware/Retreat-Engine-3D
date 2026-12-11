// The WebGPU backend: Dawn natively, emdawnwebgpu in the browser, one code through webgpu.h.
// Handles index into vectors owned by the device (id n is element n - 1).
#include <webgpu/webgpu.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "retreat_spike_render/gpu_device.hpp"
#ifndef __EMSCRIPTEN__
#include "software_adapter.hpp"
#endif

namespace retreat_spike_render {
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
    }
    return WGPUVertexFormat_Float32x3;
}

std::uint64_t padded(std::size_t size) {
    return (size + 15U) & ~std::size_t{15U};  // uniform buffers need 16, writes need 4
}

/// Shared with the callbacks, which can outlive a call.
struct ErrorLog {
    std::string first;
    void add(const std::string& message) {
        if (first.empty()) {
            first = message;
        }
    }
};

struct Texture {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    TextureDesc desc;
};

class WebGpuDevice final : public GpuDevice {
public:
    WebGpuDevice(WGPUInstance instance, WGPUAdapter adapter, WGPUDevice device, std::shared_ptr<ErrorLog> errors)
        : instance_(instance),
          adapter_(adapter),
          device_(device),
          queue_(wgpuDeviceGetQueue(device)),
          errors_(std::move(errors)) {}
    WebGpuDevice(const WebGpuDevice&) = delete;
    WebGpuDevice& operator=(const WebGpuDevice&) = delete;
    WebGpuDevice(WebGpuDevice&&) = delete;
    WebGpuDevice& operator=(WebGpuDevice&&) = delete;

    ~WebGpuDevice() override {
        for (auto* group : bind_groups_) {
            if (group != nullptr) {
                wgpuBindGroupRelease(group);
            }
        }
        for (auto* pipeline : pipelines_) {
            wgpuRenderPipelineRelease(pipeline);
        }
        for (auto* sampler : samplers_) {
            wgpuSamplerRelease(sampler);
        }
        for (auto& texture : textures_) {
            release(texture);
        }
        for (auto* buffer : buffers_) {
            if (buffer != nullptr) {
                wgpuBufferRelease(buffer);
            }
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
        WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
        config.device = device_;
        config.format = WGPUTextureFormat_RGBA8Unorm;
        config.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopyDst;
        config.width = width;
        config.height = height;
        config.presentMode = WGPUPresentMode_Fifo;
        wgpuSurfaceConfigure(surface_, &config);
    }

    [[nodiscard]] BackendKind backend() const override {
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

    BufferId create_buffer(BufferUsage usage, std::span<const std::byte> data) override {
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = padded(data.size());
        desc.usage = WGPUBufferUsage_CopyDst;
        desc.usage |= usage == BufferUsage::Uniform ? WGPUBufferUsage_Uniform
                      : usage == BufferUsage::Index ? WGPUBufferUsage_Index
                                                    : WGPUBufferUsage_Vertex;
        buffers_.push_back(wgpuDeviceCreateBuffer(device_, &desc));
        const BufferId id{static_cast<std::uint32_t>(buffers_.size())};
        write_buffer(id, data);
        return id;
    }

    void write_buffer(BufferId buffer, std::span<const std::byte> data) override {
        std::vector<std::byte> bytes(data.begin(), data.end());
        bytes.resize(padded(data.size()));
        wgpuQueueWriteBuffer(queue_, buffers_[buffer.id - 1], 0, bytes.data(), bytes.size());
    }

    // Releasing drops our reference; submitted work keeps what it uses (unlike wgpu*Destroy).
    void destroy_buffer(BufferId buffer) override {
        wgpuBufferRelease(std::exchange(buffers_[buffer.id - 1], nullptr));
    }

    void destroy_texture(TextureId texture) override {
        release(textures_[texture.id - 1]);
    }

    void destroy_bind_group(BindGroupId group) override {
        wgpuBindGroupRelease(std::exchange(bind_groups_[group.id - 1], nullptr));
    }

    TextureId create_texture(const TextureDesc& desc, std::span<const std::uint8_t> rgba) override {
        WGPUTextureDescriptor texture_desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        texture_desc.size = {.width = desc.width, .height = desc.height, .depthOrArrayLayers = 1};
        texture_desc.format = format_of(desc.format);
        texture_desc.usage = desc.usage == TextureUsage::RenderTarget
                                 ? WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc
                                 : WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        Texture texture;
        texture.desc = desc;
        texture.texture = wgpuDeviceCreateTexture(device_, &texture_desc);
        texture.view = wgpuTextureCreateView(texture.texture, nullptr);
        if (!rgba.empty()) {
            WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            destination.texture = texture.texture;
            WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow = desc.width * bytes_per_pixel;
            layout.rowsPerImage = desc.height;
            wgpuQueueWriteTexture(queue_, &destination, rgba.data(), rgba.size(), &layout, &texture_desc.size);
        }
        textures_.push_back(texture);
        return {static_cast<std::uint32_t>(textures_.size())};
    }

    SamplerId create_sampler(const SamplerDesc& desc) override {
        WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
        const auto filter = desc.linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
        const auto address = desc.repeat ? WGPUAddressMode_Repeat : WGPUAddressMode_ClampToEdge;
        sampler.magFilter = filter;
        sampler.minFilter = filter;
        sampler.addressModeU = address;
        sampler.addressModeV = address;
        samplers_.push_back(wgpuDeviceCreateSampler(device_, &sampler));
        return {static_cast<std::uint32_t>(samplers_.size())};
    }

    PipelineId create_pipeline(const PipelineDesc& desc) override {
        WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code = view_of(desc.shader.wgsl);
        WGPUShaderModuleDescriptor module_desc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.nextInChain = &wgsl.chain;
        WGPUShaderModule module = wgpuDeviceCreateShaderModule(device_, &module_desc);

        std::vector<std::vector<WGPUVertexAttribute>> attributes(desc.vertex_buffers.size());
        std::vector<WGPUVertexBufferLayout> layouts;
        for (std::size_t i = 0; i < desc.vertex_buffers.size(); ++i) {
            const VertexBufferLayout& buffer = desc.vertex_buffers[i];
            for (const VertexAttribute& attribute : buffer.attributes) {
                WGPUVertexAttribute out = WGPU_VERTEX_ATTRIBUTE_INIT;
                out.format = format_of(attribute.format);
                out.offset = attribute.offset;
                out.shaderLocation = attribute.location;
                attributes[i].push_back(out);
            }
            WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
            layout.arrayStride = buffer.stride;
            layout.stepMode = buffer.per_instance ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex;
            layout.attributeCount = attributes[i].size();
            layout.attributes = attributes[i].data();
            layouts.push_back(layout);
        }

        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format_of(desc.color_format);
        WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
        blend.color = {.operation = WGPUBlendOperation_Add,
                       .srcFactor = WGPUBlendFactor_One,
                       .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha};
        blend.alpha = blend.color;
        if (desc.blend_premultiplied) {
            color.blend = &blend;
        }
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module;
        fragment.entryPoint = {.data = "fs_main", .length = WGPU_STRLEN};
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
        depth.format = WGPUTextureFormat_Depth24Plus;
        depth.depthWriteEnabled = WGPUOptionalBool_True;
        depth.depthCompare = WGPUCompareFunction_Less;

        WGPURenderPipelineDescriptor pipeline = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pipeline.vertex.module = module;
        pipeline.vertex.entryPoint = {.data = "vs_main", .length = WGPU_STRLEN};
        pipeline.vertex.bufferCount = layouts.size();
        pipeline.vertex.buffers = layouts.data();
        pipeline.primitive.topology = WGPUPrimitiveTopology_TriangleList;
        pipeline.primitive.frontFace = WGPUFrontFace_CCW;
        pipeline.primitive.cullMode = desc.cull_back_faces ? WGPUCullMode_Back : WGPUCullMode_None;
        pipeline.depthStencil = desc.depth ? &depth : nullptr;
        pipeline.fragment = &fragment;
        pipelines_.push_back(wgpuDeviceCreateRenderPipeline(device_, &pipeline));
        wgpuShaderModuleRelease(module);
        return {static_cast<std::uint32_t>(pipelines_.size())};
    }

    BindGroupId create_bind_group(PipelineId pipeline, std::span<const BindGroupEntry> entries) override {
        WGPUBindGroupLayout layout = wgpuRenderPipelineGetBindGroupLayout(pipelines_[pipeline.id - 1], 0);
        std::vector<WGPUBindGroupEntry> out;
        for (const BindGroupEntry& entry : entries) {
            WGPUBindGroupEntry item = WGPU_BIND_GROUP_ENTRY_INIT;
            item.binding = entry.binding;
            if (entry.buffer.id != 0) {
                item.buffer = buffers_[entry.buffer.id - 1];
                item.size = wgpuBufferGetSize(item.buffer);
            }
            if (entry.texture.id != 0) {
                item.textureView = textures_[entry.texture.id - 1].view;
            }
            if (entry.sampler.id != 0) {
                item.sampler = samplers_[entry.sampler.id - 1];
            }
            out.push_back(item);
        }
        WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout = layout;
        desc.entryCount = out.size();
        desc.entries = out.data();
        bind_groups_.push_back(wgpuDeviceCreateBindGroup(device_, &desc));
        wgpuBindGroupLayoutRelease(layout);
        return {static_cast<std::uint32_t>(bind_groups_.size())};
    }

    void render(const PassDesc& pass, std::span<const Draw> draws) override {
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = textures_[pass.color.id - 1].view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = {
            .r = pass.clear_color[0], .g = pass.clear_color[1], .b = pass.clear_color[2], .a = pass.clear_color[3]};
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        if (pass.depth.id != 0) {
            depth.view = textures_[pass.depth.id - 1].view;
            depth.depthLoadOp = WGPULoadOp_Clear;
            depth.depthStoreOp = WGPUStoreOp_Store;
            depth.depthClearValue = 1.0F;
        }
        WGPURenderPassDescriptor pass_desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount = 1;
        pass_desc.colorAttachments = &color;
        pass_desc.depthStencilAttachment = pass.depth.id != 0 ? &depth : nullptr;
        WGPURenderPassEncoder encoded = wgpuCommandEncoderBeginRenderPass(encoder, &pass_desc);
        const TextureDesc& target = textures_[pass.color.id - 1].desc;
        for (const Draw& draw : draws) {
            const bool whole = draw.scissor.width == 0 || draw.scissor.height == 0;
            wgpuRenderPassEncoderSetScissorRect(encoded, whole ? 0 : draw.scissor.x, whole ? 0 : draw.scissor.y,
                                                whole ? target.width : draw.scissor.width,
                                                whole ? target.height : draw.scissor.height);
            wgpuRenderPassEncoderSetPipeline(encoded, pipelines_[draw.pipeline.id - 1]);
            wgpuRenderPassEncoderSetBindGroup(encoded, 0, bind_groups_[draw.bind_group.id - 1], 0, nullptr);
            for (std::uint32_t slot = 0; slot < draw.vertex_buffers.size(); ++slot) {
                wgpuRenderPassEncoderSetVertexBuffer(encoded, slot, buffers_[draw.vertex_buffers[slot].id - 1], 0,
                                                     WGPU_WHOLE_SIZE);
            }
            if (draw.index_buffer.id != 0) {
                wgpuRenderPassEncoderSetIndexBuffer(encoded, buffers_[draw.index_buffer.id - 1], WGPUIndexFormat_Uint32,
                                                    0, WGPU_WHOLE_SIZE);
                wgpuRenderPassEncoderDrawIndexed(encoded, draw.index_count, draw.instance_count, draw.first_index, 0,
                                                 0);
            } else {
                wgpuRenderPassEncoderDraw(encoded, draw.vertex_count, draw.instance_count, 0, 0);
            }
        }
        wgpuRenderPassEncoderEnd(encoded);
        wgpuRenderPassEncoderRelease(encoded);
        submit(encoder);
    }

    void present(TextureId color) override {
        if (surface_ == nullptr) {
            return;
        }
        WGPUSurfaceTexture target = WGPU_SURFACE_TEXTURE_INIT;
        wgpuSurfaceGetCurrentTexture(surface_, &target);
        if (target.texture == nullptr) {
            errors_->add("the surface gave no texture");
            return;
        }
        const Texture& source = textures_[color.id - 1];
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(device_, nullptr);
        WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = source.texture;
        WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        to.texture = target.texture;
        const WGPUExtent3D size{.width = source.desc.width, .height = source.desc.height, .depthOrArrayLayers = 1};
        wgpuCommandEncoderCopyTextureToTexture(encoder, &from, &to, &size);
        submit(encoder);
#ifndef __EMSCRIPTEN__
        wgpuSurfacePresent(surface_);  // the browser presents when the frame callback returns
#endif
        wgpuTextureRelease(target.texture);
    }

    void read_pixels(TextureId color, std::function<void(Pixels)> done) override {
        const Texture& source = textures_[color.id - 1];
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
            std::function<void(Pixels)> done;
            std::shared_ptr<ErrorLog> errors;
        };
        auto read = std::make_unique<Read>(Read{.buffer = buffer,
                                                .width = width,
                                                .height = height,
                                                .row = row,
                                                .done = std::move(done),
                                                .errors = errors_});
        WGPUBufferMapCallbackInfo info = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
#ifdef __EMSCRIPTEN__
        info.mode = WGPUCallbackMode_AllowSpontaneous;
#else
        info.mode = WGPUCallbackMode_WaitAnyOnly;
#endif
        info.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void* data, void*) {
            const std::unique_ptr<Read> read_back(static_cast<Read*>(data));
            Pixels pixels;
            if (status == WGPUMapAsyncStatus_Success) {
                const auto* mapped = static_cast<const std::uint8_t*>(
                    wgpuBufferGetConstMappedRange(read_back->buffer, 0, WGPU_WHOLE_MAP_SIZE));
                pixels.width = read_back->width;
                pixels.height = read_back->height;
                pixels.rgba.resize(std::size_t{read_back->width} * read_back->height * bytes_per_pixel);
                const std::size_t packed = std::size_t{read_back->width} * bytes_per_pixel;
                for (std::uint32_t y = 0; y < read_back->height; ++y) {
                    std::memcpy(pixels.rgba.data() + y * packed, mapped + std::size_t{y} * read_back->row, packed);
                }
                wgpuBufferUnmap(read_back->buffer);
            } else {
                read_back->errors->add("readback failed: " + string_of(message));
            }
            wgpuBufferRelease(read_back->buffer);
            read_back->done(std::move(pixels));
        };
        info.userdata1 = read.release();  // NOLINT: owned by the callback, which always runs once
        const WGPUFuture future = wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, desc.size, info);
#ifdef __EMSCRIPTEN__
        static_cast<void>(future);
#else
        wait(future);
#endif
    }

    [[nodiscard]] std::string error() const override {
        return errors_->first;
    }

private:
    static void release(Texture& texture) {
        if (texture.texture != nullptr) {
            wgpuTextureViewRelease(std::exchange(texture.view, nullptr));
            wgpuTextureRelease(std::exchange(texture.texture, nullptr));
        }
    }

    void submit(WGPUCommandEncoder encoder) {
        WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(queue_, 1, &commands);
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
    }

#ifndef __EMSCRIPTEN__
    void wait(WGPUFuture future) {
        WGPUFutureWaitInfo info{.future = future, .completed = false};
        if (wgpuInstanceWaitAny(instance_, 1, &info, UINT64_MAX) != WGPUWaitStatus_Success) {
            errors_->add("waiting for the GPU failed");
        }
    }
#endif

    WGPUInstance instance_;
    WGPUAdapter adapter_;
    WGPUDevice device_;
    WGPUQueue queue_;
    WGPUSurface surface_ = nullptr;
    std::shared_ptr<ErrorLog> errors_;
    std::vector<WGPUBuffer> buffers_;
    std::vector<Texture> textures_;
    std::vector<WGPUSampler> samplers_;
    std::vector<WGPURenderPipeline> pipelines_;
    std::vector<WGPUBindGroup> bind_groups_;
};

struct Creation {
    DeviceRequest request;
    DeviceReady ready;
    WGPUInstance instance = nullptr;
    WGPUSurface surface = nullptr;
    WGPUAdapter adapter = nullptr;
    std::shared_ptr<ErrorLog> errors = std::make_shared<ErrorLog>();
    std::unique_ptr<WebGpuDevice> device;
    std::string failure;
    bool finished = false;

    void finish() {
        finished = true;
        if (device && surface != nullptr) {
            device->set_surface(surface, request.surface.width, request.surface.height);
        }
        ready(std::move(device), failure);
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

void on_device(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* data, void*) {
    auto* creation = static_cast<Creation*>(data);
    if (status == WGPURequestDeviceStatus_Success) {
        creation->device =
            std::make_unique<WebGpuDevice>(creation->instance, creation->adapter, device, creation->errors);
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
    WGPURequestDeviceCallbackInfo info = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    info.mode = WGPUCallbackMode_AllowSpontaneous;
    info.callback = on_device;
    info.userdata1 = creation;
    wgpuAdapterRequestDevice(adapter, &desc, info);
}

}  // namespace

void create_webgpu_device(const DeviceRequest& request, DeviceReady ready) {
    // Lives until `finish` has run; the browser calls back after this function returns.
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
        while (!creation.finished) {
            wgpuInstanceProcessEvents(creation.instance);
        }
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
    while (!creation.finished) {
        wgpuInstanceProcessEvents(creation.instance);
    }
#endif
}

}  // namespace retreat_spike_render
