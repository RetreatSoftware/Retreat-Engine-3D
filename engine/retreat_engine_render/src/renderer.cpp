#include "retreat_engine_render/renderer.hpp"

#include <string>

#include "retreat_engine_gpu/image.hpp"

namespace retreat::engine_render {

using engine_gpu::LoadOp;

Renderer::Renderer(engine_gpu::GpuDevice& device, std::uint32_t width, std::uint32_t height)
    : device_(device), width_(width), height_(height) {
    graph_.add_target({.name = std::string(shadow_map_target),
                       .format = shadow_map_format,
                       .width = shadow_map_size,
                       .height = shadow_map_size});
    graph_.add_target({.name = std::string(scene_color_target), .format = scene_color_format});
    graph_.add_target({.name = "scene_color_msaa", .format = scene_color_format, .samples = scene_samples});
    graph_.add_target({.name = "scene_depth", .format = scene_depth_format, .samples = scene_samples});
    graph_.add_pass({.name = std::string(shadow_pass), .depth = std::string(shadow_map_target)});
    graph_.add_pass({.name = std::string(main_pass),
                     .colors = {"scene_color_msaa"},
                     .resolves = {std::string(scene_color_target)},
                     .depth = "scene_depth",
                     .reads = {std::string(shadow_map_target)}});
    graph_.add_pass(
        {.name = std::string(ui_pass), .colors = {std::string(scene_color_target)}, .color_load = LoadOp::Load});
    draws_.resize(graph_.pass_count());
    graph_.resize(device_, width, height);
}

void Renderer::resize(std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || (width == width_ && height == height_)) {
        return;
    }
    width_ = width;
    height_ = height;
    device_.resize_surface(width, height);
    graph_.resize(device_, width, height);
}

void Renderer::set_clear_color(float red, float green, float blue) {
    graph_.set_clear(main_pass, {engine_gpu::srgb_to_linear(red), engine_gpu::srgb_to_linear(green),
                                 engine_gpu::srgb_to_linear(blue), 1.0F});
}

void Renderer::add_draw(std::string_view pass, const engine_gpu::Draw& draw) {
    const std::size_t index = graph_.pass_index(pass);
    if (index < draws_.size()) {
        draws_[index].push_back(draw);
    }
}

void Renderer::render_frame() {
    graph_.execute(device_, draws_);
    for (auto& draws : draws_) {
        draws.clear();
    }
}

void Renderer::present() {
    device_.present(color());
    device_.end_frame();
}

}  // namespace retreat::engine_render
