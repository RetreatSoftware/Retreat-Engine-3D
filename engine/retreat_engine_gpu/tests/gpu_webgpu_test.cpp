// A real device, on the software adapter: native only (there is no GPU under node).
#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <string>
#include <utility>

#include "retreat_engine_gpu/gpu_device.hpp"
#include "test_shaders_generated.hpp"

namespace retreat::engine_gpu {
namespace {

// On the software adapter (WARP): what is drawn into a texture comes out the same way up when sampled, and nothing
// leaks under ASan when the device goes.
TEST(GpuDevice, a_render_target_is_sampled_the_way_up_it_was_drawn) {
    std::unique_ptr<GpuDevice> device;
    std::string why;
    create_webgpu_device({.software = true}, [&](std::unique_ptr<GpuDevice> created, std::string reason) {
        device = std::move(created);
        why = std::move(reason);
    });
    ASSERT_NE(device, nullptr) << why;
    const TextureDesc desc{.width = 8, .height = 8, .render_target = true};
    const TextureId first = device->create_texture(desc);
    const TextureId second = device->create_texture(desc);
    const PipelineId top = device->create_pipeline(
        {.shader = test_top_shader(), .color_formats = {TextureFormat::Rgba8Unorm}, .cull = CullMode::None});
    const BindGroupLayoutId layout = device->create_bind_group_layout(
        {.bindings = {{.binding = 0, .type = BindingType::Texture, .stages = ShaderStages::Fragment},
                      {.binding = 1, .type = BindingType::Sampler, .stages = ShaderStages::Fragment}}});
    const SamplerId sampler = device->create_sampler({.filter = Filter::Nearest, .mip_filter = Filter::Nearest});
    const std::array<BindGroupEntry, 2> entries{BindGroupEntry{.binding = 0, .texture = first},
                                                BindGroupEntry{.binding = 1, .sampler = sampler}};
    const BindGroupId group = device->create_bind_group(layout, entries);
    const PipelineId copy = device->create_pipeline({.shader = test_copy_shader(),
                                                     .layouts = {layout},
                                                     .color_formats = {TextureFormat::Rgba8Unorm},
                                                     .cull = CullMode::None});
    const std::array<Draw, 1> draw_top{Draw{.pipeline = top, .count = 6}};
    const std::array<Draw, 1> draw_copy{Draw{.pipeline = copy, .groups = {{{.group = group}}}, .count = 3}};
    device->render({.colors = {{.texture = first, .clear = {1.0F, 0.0F, 0.0F, 1.0F}}}}, draw_top);
    device->render({.colors = {{.texture = second}}}, draw_copy);
    Pixels pixels;
    device->read_pixels(second, [&pixels](Pixels done) { pixels = std::move(done); });
    device->end_frame();
    ASSERT_EQ(device->error(), "");
    ASSERT_EQ(pixels.rgba.size(), 8U * 8U * 4U);
    EXPECT_EQ(pixels.rgba[1], 255U) << "the top row is green";
    EXPECT_EQ(pixels.rgba[std::size_t{7} * 8 * 4], 255U) << "the bottom row is red";
}

}  // namespace
}  // namespace retreat::engine_gpu

namespace retreat::engine_gpu {
namespace {

// A read that gives up must not leave its callback to run inside the device's teardown.
TEST(GpuDevice, a_read_back_given_up_on_leaves_no_callback_behind) {
    std::unique_ptr<GpuDevice> device;
    create_webgpu_device({.software = true, .read_timeout_ms = 0},
                         [&](std::unique_ptr<GpuDevice> created, const std::string&) { device = std::move(created); });
    ASSERT_NE(device, nullptr);
    const TextureId target = device->create_texture({.width = 2048, .height = 2048, .render_target = true});
    device->render({.colors = {{.texture = target}}}, {});
    Pixels pixels;
    device->read_pixels(target, [&](Pixels done) { pixels = std::move(done); });
    ASSERT_NE(pixels.error, "") << "the copy finished within 0 ms, so nothing was given up on";
    EXPECT_EQ(device->reads_in_flight(), 0U);
    device.reset();
}

// With no time at all the picture may or may not be there; either way the caller hears once.
TEST(GpuDevice, a_read_back_reports_exactly_once_even_past_its_time_limit) {
    std::unique_ptr<GpuDevice> device;
    create_webgpu_device({.software = true, .read_timeout_ms = 0},
                         [&](std::unique_ptr<GpuDevice> created, const std::string&) { device = std::move(created); });
    ASSERT_NE(device, nullptr);
    const TextureId target = device->create_texture({.width = 64, .height = 64, .render_target = true});
    device->render({.colors = {{.texture = target}}}, {});
    int calls = 0;
    Pixels pixels;
    device->read_pixels(target, [&](Pixels done) {
        ++calls;
        pixels = std::move(done);
    });
    EXPECT_EQ(calls, 1);
    EXPECT_TRUE(pixels.error.empty() || device->error().find(pixels.error) != std::string::npos)
        << "a read that gave up is also the device's error, so a test that checks `error()` sees it";
    device.reset();
    EXPECT_NE(pixels.rgba.empty(), pixels.error.empty()) << "pixels or an error, not both";
}

}  // namespace
}  // namespace retreat::engine_gpu
