// A backend that does nothing, so the front's rules (handles, lifetime, validation) are tested on every target,
// also where there is no GPU.
#pragma once

#include <memory>
#include <string>

#include "backend.hpp"

namespace retreat::engine_gpu {

struct FakeCounts {
    int released = 0;
    int passes = 0;
};

class FakeBackend final : public GpuBackend {
public:
    explicit FakeBackend(FakeCounts& counts) : counts_(counts) {}

    [[nodiscard]] BackendKind kind() const override {
        return BackendKind::WebGpu;
    }
    [[nodiscard]] std::string adapter_name() const override {
        return "fake";
    }
    void create_buffer(std::uint32_t, BufferUsage, std::size_t) override {}
    void write_buffer(std::uint32_t, std::span<const std::byte>, std::size_t) override {}
    void create_texture(std::uint32_t, const TextureDesc&) override {}
    void write_texture(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                       std::span<const std::uint8_t>) override {}
    void create_sampler(std::uint32_t, const SamplerDesc&) override {}
    void create_layout(std::uint32_t, const BindGroupLayoutDesc&) override {}
    void create_bind_group(std::uint32_t, std::uint32_t, std::span<const BindGroupEntry>) override {}
    void create_pipeline(std::uint32_t, const PipelineDesc&) override {}
    void release_buffer(std::uint32_t) override {
        ++counts_.released;
    }
    void release_texture(std::uint32_t) override {
        ++counts_.released;
    }
    void release_sampler(std::uint32_t) override {
        ++counts_.released;
    }
    void release_layout(std::uint32_t) override {
        ++counts_.released;
    }
    void release_bind_group(std::uint32_t) override {
        ++counts_.released;
    }
    void release_pipeline(std::uint32_t) override {
        ++counts_.released;
    }
    void render(const PassDesc&, std::span<const Draw>) override {
        ++counts_.passes;
    }
    void present(std::uint32_t) override {}
    [[nodiscard]] bool has_surface() const override {
        return false;
    }
    void resize_surface(std::uint32_t, std::uint32_t) override {}
    void read_pixels(std::uint32_t, std::function<void(Pixels)> done) override {
        done({});
    }
    [[nodiscard]] std::string error() const override {
        return {};
    }

private:
    FakeCounts& counts_;
};

}  // namespace retreat::engine_gpu
