// A GPU device that does nothing but what a test scripts, so the app around it (host, snapshot, material shaders) is
// tested with no real device: creating a real software (WARP) one takes 0.3 s, over the limit of one test. The real
// device is covered by the gpu, render and ui tests. Native only: the backend header is private to the gpu library.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "backend.hpp"
#include "retreat_engine_gpu/gpu_device.hpp"

namespace retreat::engine_platform {

/// A backend that compiles nothing: a pipeline whose WGSL names `nothing_here` fails with that line, any other is
/// Pending for `pending_polls` asks and then Ready. It records what the draws used.
struct FakeShaderState {
    std::vector<std::string> wgsl_of_slot;
    std::vector<int> polls_of_slot;
    std::string last_drawn_material;  // the WGSL of the newest drawn pipeline that holds `material_color`
    int pending_polls = 2;
};

class FakeShaderBackend final : public engine_gpu::GpuBackend {
public:
    explicit FakeShaderBackend(FakeShaderState& state) : state_(state) {}
    [[nodiscard]] engine_gpu::BackendKind kind() const override {
        return engine_gpu::BackendKind::WebGpu;
    }
    [[nodiscard]] std::string adapter_name() const override {
        return "fake shader device";
    }
    void create_buffer(std::uint32_t, engine_gpu::BufferUsage, std::size_t) override {}
    void write_buffer(std::uint32_t, std::span<const std::byte>, std::size_t) override {}
    void create_texture(std::uint32_t, const engine_gpu::TextureDesc&) override {}
    void write_texture(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                       std::span<const std::uint8_t>) override {}
    void create_sampler(std::uint32_t, const engine_gpu::SamplerDesc&) override {}
    void create_layout(std::uint32_t, const engine_gpu::BindGroupLayoutDesc&) override {}
    void create_bind_group(std::uint32_t, std::uint32_t, std::span<const engine_gpu::BindGroupEntry>) override {}
    void create_pipeline(std::uint32_t slot, const engine_gpu::PipelineDesc& desc) override {
        if (state_.wgsl_of_slot.size() <= slot) {
            state_.wgsl_of_slot.resize(slot + 1);
            state_.polls_of_slot.resize(slot + 1);
        }
        state_.wgsl_of_slot[slot] = desc.shader.wgsl;
        state_.polls_of_slot[slot] = 0;
    }
    [[nodiscard]] engine_gpu::PipelineStatus pipeline_status(std::uint32_t slot) override {
        if (slot >= state_.wgsl_of_slot.size()) {
            return {};
        }
        if (++state_.polls_of_slot[slot] <= state_.pending_polls) {
            return {.state = engine_gpu::PipelineState::Pending};
        }
        const std::string& wgsl = state_.wgsl_of_slot[slot];
        const std::size_t at = wgsl.find("nothing_here");
        if (at == std::string::npos) {
            return {};
        }
        const auto line = std::count(wgsl.begin(), wgsl.begin() + static_cast<std::ptrdiff_t>(at), '\n') + 1;
        return {.state = engine_gpu::PipelineState::Failed,
                .message = std::to_string(line) + ":12 error: unresolved value 'nothing_here'\n"};
    }
    void release_buffer(std::uint32_t) override {}
    void release_texture(std::uint32_t) override {}
    void release_sampler(std::uint32_t) override {}
    void release_layout(std::uint32_t) override {}
    void release_bind_group(std::uint32_t) override {}
    void release_pipeline(std::uint32_t) override {}
    void render(const engine_gpu::PassDesc&, std::span<const engine_gpu::Draw> draws) override {
        for (const engine_gpu::Draw& draw : draws) {
            if (draw.pipeline.index < state_.wgsl_of_slot.size() &&
                state_.wgsl_of_slot[draw.pipeline.index].find("material_color") != std::string::npos) {
                state_.last_drawn_material = state_.wgsl_of_slot[draw.pipeline.index];
            }
        }
    }
    void present(std::uint32_t) override {}
    [[nodiscard]] bool has_surface() const override {
        return true;
    }
    void resize_surface(std::uint32_t, std::uint32_t) override {}
    void read_pixels(std::uint32_t, std::function<void(engine_gpu::Pixels)> done) override {
        // A small grey picture, so a snapshot has something to encode and write.
        done({.width = 8, .height = 8, .rgba = std::vector<std::uint8_t>(8U * 8U * 4U, 128)});
    }
    [[nodiscard]] std::string error() const override {
        return {};
    }

private:
    FakeShaderState& state_;
};

}  // namespace retreat::engine_platform
