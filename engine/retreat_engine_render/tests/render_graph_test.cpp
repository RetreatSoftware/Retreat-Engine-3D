#include "retreat_engine_render/render_graph.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "fake_backend.hpp"
#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_render/test_scene.hpp"

namespace retreat::engine_render {
namespace {

using engine_gpu::FakeBackend;
using engine_gpu::FakeCounts;
using engine_gpu::GpuDevice;
using engine_gpu::TextureFormat;

std::string problem(const RenderGraph& graph) {
    const auto result = graph.validate();
    return result ? "" : result.error().message;
}

TEST(RenderGraph, a_pass_reads_only_what_an_earlier_pass_wrote) {
    RenderGraph graph;
    graph.add_target({.name = "a"});
    graph.add_target({.name = "b"});
    graph.add_pass({.name = "one", .colors = {"a"}, .reads = {"b"}});
    graph.add_pass({.name = "two", .colors = {"b"}});
    EXPECT_NE(problem(graph).find("reads `b`"), std::string::npos) << problem(graph);
}

TEST(RenderGraph, a_pass_cannot_load_an_unwritten_target_or_sample_its_own) {
    RenderGraph loads;
    loads.add_target({.name = "a"});
    loads.add_pass({.name = "one", .colors = {"a"}, .color_load = engine_gpu::LoadOp::Load});
    EXPECT_NE(problem(loads).find("loads `a`"), std::string::npos) << problem(loads);

    RenderGraph feedback;
    feedback.add_target({.name = "a"});
    feedback.add_pass({.name = "one", .colors = {"a"}});
    feedback.add_pass({.name = "two", .colors = {"a"}, .reads = {"a"}});
    EXPECT_NE(problem(feedback), "");

    RenderGraph unknown;
    unknown.add_pass({.name = "one", .depth = "nothing"});
    EXPECT_NE(problem(unknown).find("unknown target"), std::string::npos) << problem(unknown);
    static_cast<void>(TextureFormat::Rgba8Unorm);
}

// The engine's own graph and scene run through the front's validation: no rule is broken, and a resize replaces the
// surface targets without leaking the old ones.
TEST(Renderer, the_scene_passes_every_rule_and_resizing_releases_the_old_targets) {
    FakeCounts counts;
    GpuDevice device{std::make_unique<FakeBackend>(counts)};
    Renderer renderer(device, 64, 48);
    EXPECT_EQ(problem(renderer.graph()), "");
    TestScene scene(device);
    const TestSceneParams all{.cube = true, .field = true, .instances = 10};
    scene.add_to(renderer, all);
    renderer.render_frame();
    renderer.present();
    ASSERT_EQ(device.error(), "");
    EXPECT_EQ(counts.passes, 3);
    const auto before = device.stats();
    renderer.resize(32, 32);
    scene.add_to(renderer, all);
    renderer.render_frame();
    renderer.present();
    ASSERT_EQ(device.error(), "");
    EXPECT_EQ(device.stats().textures, before.textures);
    EXPECT_EQ(device.stats().bind_groups, before.bind_groups);
    EXPECT_EQ(device.stats().pending_releases, 0U);
    EXPECT_GT(counts.released, 0);
}

}  // namespace
}  // namespace retreat::engine_render
