#include "glsl_es300.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

// As Tint (Dawn 20260624) writes it.
constexpr const char* tint_output =
    "#version 310 es\n"
    "precision highp float;\n"
    "layout(binding = 1, std140)\n"
    "uniform f_settings_block_ubo {\n"
    "  uvec4 inner[3];\n"
    "} v_1;\n"
    "layout(location = 0) in vec3 tint_interstage_location0;\n"
    "layout(location = 0) out vec4 fs_main_loc0_Output;\n";

TEST(GlslEs300, RewritesWhatWebGl2Rejects) {
    const auto adapted = retreat_spike_render::to_glsl_es300(tint_output);
    EXPECT_EQ(adapted.source,
              "#version 300 es\n"
              "precision highp float;\n"
              "layout(std140)\n"
              "uniform f_settings_block_ubo {\n"
              "  uvec4 inner[3];\n"
              "} v_1;\n"
              "in vec3 tint_interstage_location0;\n"
              "layout(location = 0) out vec4 fs_main_loc0_Output;\n");
    ASSERT_EQ(adapted.uniform_blocks.size(), 1U);
    EXPECT_EQ(adapted.uniform_blocks[0].name, "f_settings_block_ubo");
    EXPECT_EQ(adapted.uniform_blocks[0].binding, 1U);
}

}  // namespace
