#include "stripes.hpp"

#include <array>
#include <span>
#include <vector>

#include "retreat_engine_assets/shader_materials.hpp"
#include "retreat_engine_gpu/image.hpp"
#include "stripes_shader_generated.hpp"

namespace retreat::sandbox {

namespace {

/// stripes.wgsl's `Stripes`.
struct Stripes {
    std::array<float, 4> first_color{};
    std::array<float, 4> second_color{};
    float stripes_per_unit = 2.0F;
    float speed = 0.5F;
    std::array<float, 2> padding{};
};

std::array<float, 4> linear(float red, float green, float blue) {
    return {engine_gpu::srgb_to_linear(red), engine_gpu::srgb_to_linear(green), engine_gpu::srgb_to_linear(blue), 1.0F};
}

}  // namespace

void register_stripes(engine_api::App& app) {
    const Stripes values{.first_color = linear(1.0F, 0.8F, 0.2F), .second_color = linear(0.25F, 0.1F, 0.35F)};
    const auto bytes = std::as_bytes(std::span<const Stripes, 1>(&values, 1));
    engine_assets::register_shader_material(app, "stripes",
                                            {.path = "shaders/stripes.wgsl",
                                             .source = stripes_shader(),
                                             .skinned = stripes_skinned_shader(),
                                             .uniforms = {bytes.begin(), bytes.end()}});
}

}  // namespace retreat::sandbox
