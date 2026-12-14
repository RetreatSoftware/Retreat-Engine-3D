// One test per feature the importer has or refuses, on small glTF files built here.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <print>
#include <string>
#include <vector>

#include "retreat_engine_assets/asset_server.hpp"
#include "retreat_engine_assets/loading.hpp"
#include "retreat_engine_gpu/png.hpp"

namespace retreat::engine_assets {
namespace {

std::string base64(const Bytes& bytes) {
    constexpr std::string_view table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        std::uint32_t chunk = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            chunk = (chunk << 8U) | (i + k < bytes.size() ? bytes[i + k] : 0U);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            const bool present = i + k <= bytes.size();
            out += present ? table[(chunk >> (18U - (6U * k))) & 63U] : '=';
        }
    }
    return out;
}

/// Three corners (vec3 floats) then three u16 indices.
Bytes triangle_buffer() {
    constexpr std::array<float, 9> positions{0, 0, 0, 1, 0, 0, 0, 1, 0};
    constexpr std::array<std::uint16_t, 4> indices{0, 1, 2, 0};
    Bytes out(sizeof(positions) + sizeof(indices));
    std::memcpy(out.data(), positions.data(), sizeof(positions));
    std::memcpy(out.data() + sizeof(positions), indices.data(), sizeof(indices));
    return out;
}

/// A one-triangle glTF. `top` goes into the root object, `primitive` into the primitive.
std::string triangle(const std::string& top = "", const std::string& primitive = R"("indices":1)",
                     const std::string& node = "") {
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
"nodes":[{"mesh":0)" +
           node + R"(}],"meshes":[{"name":"tri","primitives":[{"attributes":{"POSITION":0},)" + primitive + R"(}]}],
"buffers":[{"byteLength":44,"uri":"data:application/octet-stream;base64,)" +
           base64(triangle_buffer()) + R"("}],
"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}])" +
           top + "}";
}

std::expected<ImportedModel, std::string> import(
    const std::string& json, const FileReader& read = [](const std::string& path) {
        return std::expected<Bytes, ReadError>(std::unexpected(ReadError("cannot read " + path)));
    }) {
    return import_gltf(Bytes(json.begin(), json.end()), "models/tri.gltf", read);
}

const ModelPrimitive& only_primitive(const ImportedModel& imported) {
    return imported.model->nodes.at(0).primitives.at(0);
}

Bytes white_png(std::uint32_t width, std::uint32_t height) {
    return engine_gpu::encode_png(
        {.width = width, .height = height, .rgba = std::vector<std::uint8_t>(std::size_t{width} * height * 4, 255)});
}

std::string textured(const std::string& material_extra = "") {
    return triangle(R"(,"materials":[{"name":"paint","pbrMetallicRoughness":{"baseColorTexture":{"index":0},
"baseColorFactor":[0.5,0.25,1,1],"metallicFactor":0},)" +
                        material_extra + R"("doubleSided":true}],
"textures":[{"source":0,"sampler":0}],"samplers":[{"wrapS":33071,"wrapT":33648,"magFilter":9728}],
"images":[{"uri":"../palette/white.png"}])",
                    R"("indices":1,"material":0)");
}

FileReader serving_png(std::uint32_t width = 4, std::uint32_t height = 4) {
    return [width, height](const std::string&) { return std::expected<Bytes, ReadError>(white_png(width, height)); };
}

TEST(Gltf, a_mesh_without_normals_gets_flat_ones_and_names_come_from_the_file) {
    const auto imported = import(triangle());
    ASSERT_TRUE(imported) << imported.error();
    EXPECT_EQ(imported->model->scene_name, "Scene0");
    EXPECT_EQ(imported->model->nodes.at(0).name, "GltfNode0");
    EXPECT_EQ(only_primitive(*imported).name, "tri");
    const MeshAsset& mesh = *only_primitive(*imported).mesh;
    ASSERT_EQ(mesh.vertices.size(), 3U);
    EXPECT_EQ(mesh.indices, (std::vector<std::uint32_t>{0, 1, 2}));
    EXPECT_FLOAT_EQ(mesh.vertices[0].normal[2], 1.0F);
    EXPECT_FLOAT_EQ(mesh.vertices[0].color[0], 1.0F);
}

TEST(Gltf, a_primitive_without_indices_draws_its_vertices_in_order) {
    const auto imported = import(triangle("", R"("mode":4)"));
    ASSERT_TRUE(imported) << imported.error();
    EXPECT_EQ(only_primitive(*imported).mesh->indices.size(), 3U);
}

TEST(Gltf, vertex_colors_are_read) {
    // The positions double as a vec3 color.
    const auto imported = import_gltf(
        [] {
            std::string json = triangle();
            json.replace(json.find(R"("POSITION":0)"), 12, R"("POSITION":0,"COLOR_0":0)");
            return Bytes(json.begin(), json.end());
        }(),
        "tri.gltf", serving_png());
    ASSERT_TRUE(imported) << imported.error();
    const auto& vertices = only_primitive(*imported).mesh->vertices;
    EXPECT_FLOAT_EQ(vertices[1].color[0], 1.0F);
    EXPECT_FLOAT_EQ(vertices[1].color[1], 0.0F);
    EXPECT_FLOAT_EQ(vertices[1].color[3], 1.0F);
}

TEST(Gltf, a_node_matrix_becomes_translation_rotation_and_scale) {
    const auto imported = import(triangle("", R"("indices":1)", R"(,"matrix":[2,0,0,0,0,2,0,0,0,0,2,0,3,4,5,1])"));
    ASSERT_TRUE(imported) << imported.error();
    const auto& local = imported->model->nodes.at(0).local;
    EXPECT_FLOAT_EQ(local.translation.x, 3.0F);
    EXPECT_FLOAT_EQ(local.scale.y, 2.0F);
    EXPECT_FLOAT_EQ(local.rotation.w, 1.0F);
}

TEST(Gltf, an_external_texture_is_named_next_to_the_file_with_its_sampler_and_material) {
    const auto imported = import(textured(R"("alphaMode":"MASK","alphaCutoff":0.25,)"), serving_png());
    ASSERT_TRUE(imported) << imported.error();
    const ModelPrimitive& primitive = only_primitive(*imported);
    EXPECT_EQ(primitive.name, "tri.paint");
    const MaterialAsset& material = *primitive.material;
    EXPECT_EQ(material.base_texture.texture->path, "palette/white.png");
    EXPECT_EQ(material.base_texture.texture->state, AssetState::Loading) << "the asset server loads it";
    EXPECT_EQ(material.base_texture.sampler.address_u, engine_gpu::AddressMode::ClampToEdge);
    EXPECT_EQ(material.base_texture.sampler.address_v, engine_gpu::AddressMode::MirrorRepeat);
    EXPECT_EQ(material.base_texture.sampler.filter, engine_gpu::Filter::Nearest);
    EXPECT_FLOAT_EQ(material.base_color[1], 0.25F);
    EXPECT_FLOAT_EQ(material.metallic, 0.0F);
    EXPECT_FLOAT_EQ(material.roughness, 1.0F);
    EXPECT_EQ(material.alpha_mode, AlphaMode::Mask);
    EXPECT_FLOAT_EQ(material.alpha_cutoff, 0.25F);
    EXPECT_TRUE(material.double_sided);
    const std::string json = textured();
    EXPECT_EQ(gltf_dependencies(Bytes(json.begin(), json.end()), "models/tri.gltf").value_or({"?"}),
              std::vector<std::string>{})
        << "a texture file is a request of its own, not part of the model's fetch";
}

TEST(Gltf, a_texture_over_2048_is_downscaled_by_dropping_mips_and_said) {
    std::string warning;
    const auto texture = decode_texture(white_png(4096, 16), "palette/white.png", warning);
    ASSERT_TRUE(texture) << texture.error();
    EXPECT_EQ((*texture)->levels.front().width, engine_gpu::max_texture_size);
    EXPECT_NE(warning.find("white.png"), std::string::npos) << warning;
}

TEST(AssetServer, an_external_texture_loads_on_its_own_and_the_model_waits_for_it) {
    const std::string json = textured();
    // NOLINTNEXTLINE(bugprone-exception-escape): the implicit move of the captured string
    AssetServer server(std::make_unique<SyncAssetBackend>([json](const std::string& path) {
                           return std::expected<Bytes, ReadError>(
                               path.ends_with(".gltf") ? Bytes(json.begin(), json.end()) : white_png(4, 4));
                       }),
                       true);
    const auto slot = server.request_model("models/tri.gltf");
    std::string error;
    static_cast<void>(server.update());
    EXPECT_EQ(loaded_state(*slot, error), AssetState::Loading);
    static_cast<void>(server.update());
    ASSERT_EQ(loaded_state(*slot, error), AssetState::Ready) << error;
    EXPECT_EQ(slot->data->textures.at(0)->levels.size(), 3U) << "4x4 has three mip levels";
}

TEST(Gltf, emissive_strength_multiplies_the_emissive_color) {
    const auto imported = import(triangle(R"(,"extensionsUsed":["KHR_materials_emissive_strength"],
"materials":[{"emissiveFactor":[1,0.5,0],"extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":4}}}])",
                                          R"("indices":1,"material":0)"));
    ASSERT_TRUE(imported) << imported.error();
    EXPECT_FLOAT_EQ(only_primitive(*imported).material->emissive[1], 2.0F);
}

void expect_refused(const std::string& json, const std::string& reason) {
    const auto imported = import(json, serving_png());
    ASSERT_FALSE(imported) << "expected: " << reason;
    EXPECT_NE(imported.error().find(reason), std::string::npos) << imported.error();
    EXPECT_NE(imported.error().find("models/tri.gltf"), std::string::npos) << imported.error();
}

TEST(Gltf, unsupported_features_are_refused_naming_the_file) {
    expect_refused("not a model", "models/tri.gltf");
    expect_refused(triangle(R"(,"extensionsUsed":["KHR_texture_basisu"],"extensionsRequired":["KHR_texture_basisu"])"),
                   "KHR_texture_basisu");
    expect_refused(triangle("", R"("indices":1,"mode":1)"), "only triangle lists");
    expect_refused(triangle("", R"("indices":1,"targets":[{"POSITION":0}])"), "morph targets");
    expect_refused(textured(R"("normalTexture":{"index":0},)"), "normal, occlusion or metallic-roughness");
}

#ifndef __EMSCRIPTEN__
// By hand: RETREAT_ASSET_SCAN_DIRS=<folder>;<folder> imports every .glb and .gltf under them.
TEST(Gltf, the_games_assets_import) {
    const char* const dirs = std::getenv("RETREAT_ASSET_SCAN_DIRS");  // NOLINT(concurrency-mt-unsafe): one thread
    if (dirs == nullptr) {
        GTEST_SKIP() << "set RETREAT_ASSET_SCAN_DIRS to the games' asset folders";
    }
    std::string rest = dirs;
    std::size_t imported = 0;
    while (!rest.empty()) {
        const std::size_t cut = rest.find(';');
        const std::string root = rest.substr(0, cut);
        rest = cut == std::string::npos ? "" : rest.substr(cut + 1);
        const FileReader read = folder_reader(root);
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
            const std::string extension = entry.path().extension().string();
            if (extension != ".glb" && extension != ".gltf") {
                continue;
            }
            const std::string path = std::filesystem::relative(entry.path(), root).generic_string();
            const auto bytes = read(path);
            ASSERT_TRUE(bytes) << bytes.error().message;
            const auto model = import_gltf(*bytes, path, read);
            EXPECT_TRUE(model) << root << ": " << model.error();
            ++imported;
        }
    }
    std::println("imported {} models", imported);
}
#endif

}  // namespace
}  // namespace retreat::engine_assets
