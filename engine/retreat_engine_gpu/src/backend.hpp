// The thin backend under GpuDevice. The front has already validated every call: ids are live, sizes are within the
// baseline limits, bindings match. A backend keeps its objects in vectors indexed by the handle's `index` (a slot
// is reused only after `release_*`), and only reports what the graphics API itself rejects (`error`).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

#include "retreat_engine_gpu/gpu_device.hpp"

namespace retreat::engine_gpu {

class GpuBackend {
public:
    GpuBackend() = default;
    GpuBackend(const GpuBackend&) = delete;
    GpuBackend& operator=(const GpuBackend&) = delete;
    GpuBackend(GpuBackend&&) = delete;
    GpuBackend& operator=(GpuBackend&&) = delete;
    virtual ~GpuBackend() = default;

    [[nodiscard]] virtual BackendKind kind() const = 0;
    [[nodiscard]] virtual std::string adapter_name() const = 0;

    virtual void create_buffer(std::uint32_t slot, BufferUsage usage, std::size_t size) = 0;
    virtual void write_buffer(std::uint32_t slot, std::span<const std::byte> data, std::size_t offset) = 0;
    virtual void create_texture(std::uint32_t slot, const TextureDesc& desc) = 0;
    virtual void write_texture(std::uint32_t slot, std::uint32_t level, std::uint32_t width, std::uint32_t height,
                               std::span<const std::uint8_t> rgba) = 0;
    virtual void create_sampler(std::uint32_t slot, const SamplerDesc& desc) = 0;
    virtual void create_layout(std::uint32_t slot, const BindGroupLayoutDesc& desc) = 0;
    virtual void create_bind_group(std::uint32_t slot, std::uint32_t layout_slot,
                                   std::span<const BindGroupEntry> entries) = 0;
    virtual void create_pipeline(std::uint32_t slot, const PipelineDesc& desc) = 0;
    /// As create_pipeline, but a compile error is kept for `pipeline_status` instead of `error`.
    virtual void create_checked_pipeline(std::uint32_t slot, const PipelineDesc& desc) {
        create_pipeline(slot, desc);
    }
    [[nodiscard]] virtual PipelineStatus pipeline_status(std::uint32_t /*slot*/) {
        return {};
    }

    virtual void release_buffer(std::uint32_t slot) = 0;
    virtual void release_texture(std::uint32_t slot) = 0;
    virtual void release_sampler(std::uint32_t slot) = 0;
    virtual void release_layout(std::uint32_t slot) = 0;
    virtual void release_bind_group(std::uint32_t slot) = 0;
    virtual void release_pipeline(std::uint32_t slot) = 0;

    virtual void render(const PassDesc& pass, std::span<const Draw> draws) = 0;
    virtual void present(std::uint32_t texture_slot) = 0;
    /// Once per frame, after the released objects were handed back.
    virtual void end_frame() {}
    [[nodiscard]] virtual bool has_surface() const = 0;
    virtual void resize_surface(std::uint32_t width, std::uint32_t height) = 0;
    virtual void read_pixels(std::uint32_t texture_slot, std::function<void(Pixels)> done) = 0;

    [[nodiscard]] virtual std::size_t reads_in_flight() const {
        return 0;
    }

    /// The first error the graphics API reported, or empty.
    [[nodiscard]] virtual std::string error() const = 0;
};

}  // namespace retreat::engine_gpu
