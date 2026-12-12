#include "retreat_engine_gpu/gpu_device.hpp"

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "fake_backend.hpp"
#include "test_shaders_generated.hpp"

namespace retreat::engine_gpu {
namespace {

struct Fake {
    FakeCounts counts;
    GpuDevice device{std::make_unique<FakeBackend>(counts)};
};

TEST(GpuDevice, a_destroyed_handle_is_refused_and_released_at_the_end_of_the_frame) {
    Fake fake;
    const BufferId buffer = fake.device.create_buffer(BufferUsage::Uniform, 64);
    fake.device.destroy(buffer);
    EXPECT_EQ(fake.device.stats().buffers, 0U);
    EXPECT_EQ(fake.device.stats().pending_releases, 1U);
    EXPECT_EQ(fake.counts.released, 0);
    fake.device.end_frame();
    EXPECT_EQ(fake.counts.released, 1);
    EXPECT_EQ(fake.device.stats().pending_releases, 0U);
    EXPECT_EQ(fake.device.error(), "");

    const BufferId reused = fake.device.create_buffer(BufferUsage::Uniform, 64);
    EXPECT_EQ(reused.index, buffer.index);
    EXPECT_FALSE(reused == buffer);
    const std::array<std::byte, 4> data{};
    fake.device.write_buffer(buffer, data);
    EXPECT_NE(fake.device.error().find("destroyed"), std::string::npos) << fake.device.error();
}

TEST(GpuDevice, destroying_a_resource_invalidates_the_bind_groups_that_use_it) {
    Fake fake;
    const BufferId buffer = fake.device.create_buffer(BufferUsage::Uniform, 64);
    const BindGroupLayoutId layout = fake.device.create_bind_group_layout({.bindings = {{.binding = 0, .size = 64}}});
    const std::array<BindGroupEntry, 1> entries{BindGroupEntry{.binding = 0, .buffer = buffer}};
    ASSERT_TRUE(fake.device.create_bind_group(layout, entries));
    EXPECT_EQ(fake.device.stats().bind_groups, 1U);
    fake.device.destroy(buffer);
    EXPECT_EQ(fake.device.stats().bind_groups, 0U);
    EXPECT_EQ(fake.device.error(), "");
}

TEST(GpuDevice, destroying_a_layout_takes_its_bind_groups_with_it) {
    Fake fake;
    const BufferId buffer = fake.device.create_buffer(BufferUsage::Uniform, 64);
    const BindGroupLayoutId layout = fake.device.create_bind_group_layout({.bindings = {{.binding = 0, .size = 64}}});
    const std::array<BindGroupEntry, 1> entries{BindGroupEntry{.binding = 0, .buffer = buffer}};
    ASSERT_TRUE(fake.device.create_bind_group(layout, entries));
    fake.device.destroy(layout);
    EXPECT_EQ(fake.device.stats().bind_groups, 0U);
    fake.device.end_frame();
    EXPECT_EQ(fake.device.error(), "");
}

TEST(GpuDevice, a_draw_past_the_vertex_buffer_and_a_wrapping_scissor_are_refused) {
    Fake fake;
    const TextureId target = fake.device.create_texture({.width = 8, .height = 8, .render_target = true});
    const PipelineId pipeline =
        fake.device.create_pipeline({.shader = test_top_shader(),
                                     .vertex_buffers = {{.stride = 12, .attributes = {{.location = 0}}}},
                                     .color_formats = {TextureFormat::Rgba8Unorm}});
    const BufferId vertices = fake.device.create_buffer(BufferUsage::Vertex, 36);
    ASSERT_EQ(fake.device.error(), "");
    const std::array<Draw, 1> draws{Draw{.pipeline = pipeline, .vertex_buffers = {{{.buffer = vertices}}}, .count = 6}};
    fake.device.render({.colors = {{.texture = target}}}, draws);
    EXPECT_NE(fake.device.error().find("room for the draw"), std::string::npos) << fake.device.error();
    EXPECT_EQ(fake.counts.passes, 0);

    Fake other;
    const TextureId texture = other.device.create_texture({.width = 8, .height = 8, .render_target = true});
    other.device.render(
        {.colors = {{.texture = texture}}, .viewport = Rect{.x = 0xFFFFFFF0U, .width = 32, .height = 8}}, {});
    EXPECT_NE(other.device.error().find("viewport"), std::string::npos) << other.device.error();
}

TEST(GpuDevice, a_binding_the_pipeline_layouts_do_not_cover_is_a_loud_error) {
    Fake fake;
    const PipelineId pipeline =
        fake.device.create_pipeline({.shader = test_copy_shader(), .color_formats = {TextureFormat::Rgba8Unorm}});
    EXPECT_FALSE(pipeline);
    EXPECT_NE(fake.device.error().find("@group(0) @binding(0)"), std::string::npos) << fake.device.error();
}

TEST(GpuDevice, the_shader_build_reports_every_binding_and_glsl_uniform) {
    const ShaderSource shader = test_copy_shader();
    ASSERT_EQ(shader.bindings.size(), 2U);
    EXPECT_EQ(shader.bindings[0].type, BindingType::Texture);
    EXPECT_EQ(shader.bindings[1].type, BindingType::Sampler);
    ASSERT_EQ(shader.glsl_uniforms.size(), 1U);
    EXPECT_EQ(shader.glsl_uniforms[0].sampler_binding, 1);
    EXPECT_EQ(shader.glsl_vertex.rfind("#version 300 es", 0), 0U);
}

}  // namespace
}  // namespace retreat::engine_gpu
