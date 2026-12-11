// The spike's picture: the Fox (lit, textured) beside a cube with the custom stripes material,
// or `instances` textured cubes drawn in one instanced draw (the frame-time measurement).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "retreat_spike_render/gpu_device.hpp"

namespace retreat_spike_render {

struct SceneConfig {
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::uint32_t instances = 0;  // 0: the fox and the striped cube
};

class Scene {
public:
    /// `fox_glb` is the content of Fox.glb. Check `device.error()` afterwards.
    Scene(GpuDevice& device, std::span<const std::byte> fox_glb, const SceneConfig& config);

    /// Renders one frame at `seconds` into the offscreen color target.
    void render(float seconds);

    [[nodiscard]] TextureId color() const {
        return color_;
    }

private:
    GpuDevice& device_;
    TextureId color_;
    TextureId depth_;
    BufferId frame_uniform_;
    std::vector<Draw> draws_;
    std::vector<float> frame_data_;
};

}  // namespace retreat_spike_render
