// Every engine shader compiles for both backends: the WGSL as a WebGPU pipeline (the scene on the software adapter),
// the GLSL ES 3.00 translation through glslang, the reference compiler. A new shader is added to `engine_shaders`.
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "gpu_shaders_generated.hpp"
#include "material_shader_generated.hpp"
#include "render_shaders_generated.hpp"
#include "retreat_engine_render/mesh_scene.hpp"
#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_render/test_scene.hpp"

namespace retreat::engine_render {
namespace {

// The software rasterizer on a loaded PC took 166 s for one frame, past the 30 s default read limit (queue 958b), and
// the test then indexed an empty picture. A test device waits as long as ctest does: a real hang is ctest's timeout.
constexpr std::uint32_t software_read_timeout_ms = 600'000;

std::vector<engine_gpu::ShaderSource> engine_shaders() {
    return {engine_gpu::present_shader(), mesh_shader(),           shadow_depth_shader(),
            instanced_shader(),           scene_mesh_shader(),     shadow_mesh_shader(),
            skinned_mesh_shader(),        material_plain_shader(), material_plain_skinned_shader(),
            skinned_shadow_mesh_shader()};
}

std::string compile_glsl(EShLanguage stage, const std::string& source) {
    glslang::TShader shader(stage);
    const char* text = source.c_str();
    shader.setStrings(&text, 1);
    const bool ok = shader.parse(GetDefaultResources(), 100, false, EShMsgDefault);
    return ok ? "" : shader.getInfoLog();
}

TEST(EngineShaders, the_webgl2_translations_compile_as_glsl_es_300) {
    glslang::InitializeProcess();
    for (const engine_gpu::ShaderSource& source : engine_shaders()) {
        EXPECT_EQ(source.glsl_vertex.rfind("#version 300 es", 0), 0U) << source.name;
        EXPECT_EQ(compile_glsl(EShLangVertex, source.glsl_vertex), "") << source.name;
        EXPECT_EQ(compile_glsl(EShLangFragment, source.glsl_fragment), "") << source.name;
    }
    glslang::FinalizeProcess();
}

TEST(EngineShaders, the_whole_scene_draws_on_the_software_adapter_without_an_error) {
    std::unique_ptr<engine_gpu::GpuDevice> device;
    std::string why;
    engine_gpu::create_webgpu_device({.software = true, .read_timeout_ms = software_read_timeout_ms},
                                     [&](std::unique_ptr<engine_gpu::GpuDevice> created, std::string reason) {
                                         device = std::move(created);
                                         why = std::move(reason);
                                     });
    ASSERT_NE(device, nullptr) << why;
    Renderer renderer(*device, 64, 48);
    TestScene scene(*device);
    scene.add_to(renderer, {.cube = true, .field = true, .instances = 50});
    renderer.render_frame();
    renderer.present();
    engine_gpu::Pixels pixels;
    device->read_pixels(renderer.color(), [&pixels](engine_gpu::Pixels done) { pixels = std::move(done); });
    EXPECT_EQ(device->error(), "");
    EXPECT_EQ(pixels.width, 64U);
}

// Every alpha mode, a mirrored and a double-sided mesh, a texture that is there and one still loading.
TEST(MeshScene, draws_every_kind_of_material_and_frees_what_nobody_holds) {
    std::unique_ptr<engine_gpu::GpuDevice> device;
    engine_gpu::create_webgpu_device(
        {.software = true, .read_timeout_ms = software_read_timeout_ms},
        [&](std::unique_ptr<engine_gpu::GpuDevice> created, const std::string&) { device = std::move(created); });
    ASSERT_NE(device, nullptr);
    Renderer renderer(*device, 64, 48);
    MeshScene scene(*device);

    auto mesh = std::make_shared<engine_assets::MeshAsset>();
    mesh->vertices = {{.position = {-5, -5, 0}, .normal = {0, 0, 1}, .color = {1, 1, 1, 1}},
                      {.position = {5, -5, 0}, .normal = {0, 0, 1}, .color = {1, 1, 1, 1}},
                      {.position = {0, 5, 0}, .normal = {0, 0, 1}, .color = {1, 1, 1, 1}}};
    mesh->indices = {0, 1, 2};
    auto texture = std::make_shared<engine_assets::TextureAsset>();
    texture->state = engine_assets::AssetState::Ready;
    texture->levels = engine_gpu::mip_chain(2, 2, std::vector<std::uint8_t>(16, 255));
    std::vector<SceneItem> items;
    for (const auto mode :
         {engine_assets::AlphaMode::Opaque, engine_assets::AlphaMode::Mask, engine_assets::AlphaMode::Blend}) {
        auto material = std::make_shared<engine_assets::MaterialAsset>();
        material->alpha_mode = mode;
        material->double_sided = mode == engine_assets::AlphaMode::Mask;
        material->base_texture.texture = texture;
        material->emissive_texture.texture = std::make_shared<engine_assets::TextureAsset>();
        items.push_back({.mesh = mesh, .material = material});
    }
    items[0].transform.linear.row0.x = -1.0F;
    // A shadowed sun and a shadowed lamp: both atlases are made and drawn into.
    const SceneLights lights{
        .ambient = {80.0F, 80.0F, 80.0F},
        .suns = {{.to_sun = {0.0F, 0.0F, 1.0F}, .color = {10000.0F, 10000.0F, 10000.0F}, .shadows = true}},
        .lamps = {{.position = {0.0F, 0.0F, 3.0F}, .color = {1000.0F, 1000.0F, 1000.0F}, .shadows = true}}};
    scene.add_to(renderer, {.eye = {0, 0, 5}}, lights, items);
    renderer.render_frame();
    engine_gpu::Pixels pixels;
    device->read_pixels(renderer.color(), [&pixels](engine_gpu::Pixels done) { pixels = std::move(done); });
    device->end_frame();
    ASSERT_EQ(device->error(), "");
    const std::size_t middle = (std::size_t{24} * 64 + 32) * 4;
    ASSERT_GT(pixels.rgba.size(), middle);
    EXPECT_GT(pixels.rgba[middle], 100U) << "the white triangle is lit";
    EXPECT_EQ(scene.uploaded_meshes(), 1U);
    EXPECT_EQ(scene.uploaded_textures(), 1U);
    EXPECT_TRUE(texture->levels.empty()) << "the pixels moved to the GPU";

    items.clear();
    mesh.reset();
    texture.reset();
    scene.add_to(renderer, {}, {}, items);
    renderer.render_frame();
    device->end_frame();
    EXPECT_EQ(scene.uploaded_meshes(), 0U);
    EXPECT_EQ(scene.uploaded_textures(), 0U);
    EXPECT_EQ(device->error(), "");
}

// Copies of one mesh and material are one draw call, each at its own place; what is outside the view is not drawn.
TEST(MeshScene, repeated_meshes_are_instanced_and_culled) {
    std::unique_ptr<engine_gpu::GpuDevice> device;
    engine_gpu::create_webgpu_device(
        {.software = true, .read_timeout_ms = software_read_timeout_ms},
        [&](std::unique_ptr<engine_gpu::GpuDevice> created, const std::string&) { device = std::move(created); });
    ASSERT_NE(device, nullptr);
    Renderer renderer(*device, 64, 48);
    MeshScene scene(*device);
    auto mesh = std::make_shared<engine_assets::MeshAsset>();
    mesh->vertices = {{.position = {-0.3F, -0.3F, 0}, .normal = {0, 0, 1}, .color = {1, 1, 1, 1}},
                      {.position = {0.3F, -0.3F, 0}, .normal = {0, 0, 1}, .color = {1, 1, 1, 1}},
                      {.position = {0, 0.3F, 0}, .normal = {0, 0, 1}, .color = {1, 1, 1, 1}}};
    mesh->indices = {0, 1, 2};
    auto material = std::make_shared<engine_assets::MaterialAsset>();
    material->emissive = {1.0F, 1.0F, 1.0F};
    std::vector<SceneItem> items(3, SceneItem{.mesh = mesh, .material = material});
    items[0].transform.translation.x = -1.0F;
    items[1].transform.translation.x = 1.0F;
    items[2].transform.translation.x = 1000.0F;  // outside the view
    scene.add_to(renderer, {.eye = {0, 0, 5}}, {}, items);
    renderer.render_frame();
    engine_gpu::Pixels pixels;
    device->read_pixels(renderer.color(), [&pixels](engine_gpu::Pixels done) { pixels = std::move(done); });
    device->end_frame();
    ASSERT_EQ(device->error(), "");
    ASSERT_FALSE(pixels.rgba.empty()) << "no picture: " << pixels.error;
    EXPECT_EQ(scene.stats().visible, 2U);
    EXPECT_EQ(scene.stats().draws, 1U);
    EXPECT_EQ(scene.stats().casters, 3U) << "what is outside the view may still cast into it";
    EXPECT_EQ(scene.stats().caster_draws, 1U);
    const auto red_at = [&pixels](std::size_t x, std::size_t y) { return pixels.rgba.at((y * 64 + x) * 4); };
    EXPECT_GT(red_at(21, 25), 100U) << "the left copy";
    EXPECT_GT(red_at(43, 25), 100U) << "the right copy";
    EXPECT_LT(red_at(32, 25), 100U) << "nothing between them";
}

}  // namespace
}  // namespace retreat::engine_render
