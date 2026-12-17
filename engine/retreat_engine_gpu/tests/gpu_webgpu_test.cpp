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

// One software (WARP) device for the whole run, made before the first test: creating one takes 0.3 s, over the limit
// of one test. A test that uses it frees what it makes and checks `error()`.
class SoftwareDevice final : public ::testing::Environment {
public:
    void SetUp() override {
        create_webgpu_device({.software = true}, [this](std::unique_ptr<GpuDevice> created, std::string reason) {
            device_ = std::move(created);
            why_ = std::move(reason);
        });
    }
    void TearDown() override {
        device_.reset();
    }
    GpuDevice* device() {
        return device_.get();
    }
    const std::string& why() const {
        return why_;
    }

private:
    std::unique_ptr<GpuDevice> device_;
    std::string why_;
};

SoftwareDevice* const software_device = [] {
    auto* environment = new SoftwareDevice;  // NOLINT(cppcoreguidelines-owning-memory): gtest owns it
    ::testing::AddGlobalTestEnvironment(environment);
    return environment;
}();

// On the software adapter (WARP): what is drawn into a texture comes out the same way up when sampled.
TEST(GpuDevice, a_render_target_is_sampled_the_way_up_it_was_drawn) {
    GpuDevice* const device = software_device->device();
    ASSERT_NE(device, nullptr) << software_device->why();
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
    for (const TextureId texture : {first, second}) {
        device->destroy(texture);
    }
    device->destroy(group);
    device->destroy(layout);
    device->destroy(sampler);
    device->destroy(top);
    device->destroy(copy);
    device->end_frame();
}

}  // namespace
}  // namespace retreat::engine_gpu
