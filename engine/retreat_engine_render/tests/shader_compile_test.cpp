// Every engine shader compiles for both backends: the WGSL as a WebGPU pipeline (the scene on the software adapter),
// the GLSL ES 3.00 translation through glslang, the reference compiler. A new shader is added to `engine_shaders`.
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "gpu_shaders_generated.hpp"
#include "render_shaders_generated.hpp"
#include "retreat_engine_render/renderer.hpp"
#include "retreat_engine_render/test_scene.hpp"

namespace retreat::engine_render {
namespace {

std::vector<engine_gpu::ShaderSource> engine_shaders() {
    return {engine_gpu::present_shader(), mesh_shader(), shadow_depth_shader(), instanced_shader()};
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
    engine_gpu::create_webgpu_device({.software = true},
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

}  // namespace
}  // namespace retreat::engine_render
