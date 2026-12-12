// The frame's passes in the order they run, and the targets they draw into. Declared once; the draws of each pass are
// given per frame. Order is the declaration order (nothing is reordered: WebGPU inserts barriers itself and GL has
// none); `validate` checks that the order makes sense.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_gpu/gpu_device.hpp"

namespace retreat::engine_render {

enum class RenderErrorCode : std::uint8_t { BadGraph };

struct RenderError {
    RenderErrorCode code = RenderErrorCode::BadGraph;
    std::string message{};
};

struct TargetDesc {
    std::string name{};
    engine_gpu::TextureFormat format = engine_gpu::TextureFormat::Rgba8UnormSrgb;
    std::uint32_t samples = 1;
    /// Both 0: the size of the frame (recreated by `resize`).
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct PassNode {
    std::string name{};
    /// Color targets; `resolves`, if not empty, names a single-sample target per color target.
    std::vector<std::string> colors{};
    std::vector<std::string> resolves{};
    std::string depth{};  // empty: none
    /// Targets the pass's draws sample.
    std::vector<std::string> reads{};
    engine_gpu::LoadOp color_load = engine_gpu::LoadOp::Clear;
    engine_gpu::LoadOp depth_load = engine_gpu::LoadOp::Clear;
};

class RenderGraph {
public:
    void add_target(TargetDesc target);
    void add_pass(PassNode pass);

    /// Names are unique and known; a pass reads or loads only what an earlier pass wrote; no pass samples a target it
    /// renders into; resolve targets pair a multisampled color with a single-sample one.
    [[nodiscard]] std::expected<void, RenderError> validate() const;

    /// Creates the targets for a frame of `width` x `height`, replacing earlier ones (their bind groups become
    /// invalid: `generation` changes, and whoever sampled a target rebuilds its groups).
    void resize(engine_gpu::GpuDevice& device, std::uint32_t width, std::uint32_t height);
    [[nodiscard]] std::uint64_t generation() const {
        return generation_;
    }
    /// The texture of a target (null before `resize` or for an unknown name).
    [[nodiscard]] engine_gpu::TextureId texture(std::string_view target) const;

    /// Linear RGBA clear color of a pass's color targets (by pass name).
    void set_clear(std::string_view pass, const std::array<float, 4>& color);
    /// Index of a pass in the run order, or `pass_count()` for an unknown name.
    [[nodiscard]] std::size_t pass_index(std::string_view pass) const;
    [[nodiscard]] std::size_t pass_count() const {
        return passes_.size();
    }

    /// Runs every pass; `draws[i]` are pass i's draws (`draws.size() == pass_count()`).
    void execute(engine_gpu::GpuDevice& device, std::span<const std::vector<engine_gpu::Draw>> draws) const;

private:
    struct Target {
        TargetDesc desc;
        engine_gpu::TextureId texture{};
    };
    [[nodiscard]] const Target* find(std::string_view name) const;

    std::vector<Target> targets_;
    std::vector<PassNode> passes_;
    std::vector<std::array<float, 4>> clears_;
    std::uint64_t generation_ = 0;
};

}  // namespace retreat::engine_render
