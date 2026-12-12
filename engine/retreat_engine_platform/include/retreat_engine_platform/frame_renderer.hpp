// Draws the E3 test frame offscreen: a clear color and one lit, rotating cube. Task R1 replaces it with the real
// renderer; what stays is the contract: render into `color()`, a GpuDevice texture that is then presented to the
// window or read back for `snapshot`.
#pragma once

#include <cstdint>

#include "retreat_engine_gpu/gpu_device.hpp"

namespace retreat::engine_platform {

struct FrameParams {
    // sRGB 0-1.
    float clear_r = 0.0F;
    float clear_g = 0.0F;
    float clear_b = 0.0F;
    bool cube_shown = true;
    // The cube turns by this many radians about the up axis. The engine passes a function of the fixed tick, so a
    // scripted picture is the same on every run.
    float cube_angle = 0.0F;
};

class FrameRenderer {
public:
    // Creates the targets and the cube's pipeline. Check `device.error()` afterwards.
    FrameRenderer(engine_gpu::GpuDevice& device, std::uint32_t width, std::uint32_t height);

    void render(const FrameParams& params);

    [[nodiscard]] engine_gpu::TextureId color() const {
        return color_;
    }

private:
    engine_gpu::GpuDevice& device_;
    std::uint32_t width_;
    std::uint32_t height_;
    engine_gpu::TextureId color_;
    engine_gpu::TextureId depth_;
    engine_gpu::BufferId frame_uniform_;
    engine_gpu::BufferId cube_vertices_;
    engine_gpu::PipelineId pipeline_;
    engine_gpu::BindGroupId bind_group_;
};

}  // namespace retreat::engine_platform
