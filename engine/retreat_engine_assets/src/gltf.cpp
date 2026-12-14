// glTF 2.0 import with cgltf. Rules follow Bevy's loader where the Rust build's behavior shows (names, flat normals
// for meshes without them, sRGB base color and emissive textures).
#include <cgltf.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

#include "retreat_engine_assets/asset_path.hpp"
#include "retreat_engine_assets/loading.hpp"

namespace retreat::engine_assets {

namespace {

using coresdk_math::Quat;
using coresdk_math::Vec3;

struct CgltfFree {
    void operator()(cgltf_data* data) const {
        cgltf_free(data);
    }
};
using Gltf = std::unique_ptr<cgltf_data, CgltfFree>;

constexpr std::string_view emissive_strength_extension = "KHR_materials_emissive_strength";

std::string result_text(cgltf_result result) {
    switch (result) {
        case cgltf_result_data_too_short:
            return "the file is cut short";
        case cgltf_result_unknown_format:
            return "it is not a glTF file";
        case cgltf_result_invalid_json:
            return "its JSON is invalid";
        case cgltf_result_invalid_gltf:
            return "it breaks the glTF rules (an index or a size is out of range)";
        case cgltf_result_legacy_gltf:
            return "it is glTF 1.0; export it as glTF 2.0";
        default:
            return "it could not be read";
    }
}

std::unexpected<std::string> fail(const std::string& path, const std::string& what) {
    return std::unexpected("`" + path + "`: " + what);
}

std::expected<Gltf, std::string> parse(std::span<const std::uint8_t> file, const std::string& path) {
    const cgltf_options options{};
    cgltf_data* raw = nullptr;
    const cgltf_result result = cgltf_parse(&options, file.data(), file.size(), &raw);
    Gltf data(raw);
    if (result != cgltf_result_success) {
        return fail(path, result_text(result));
    }
    return data;
}

bool is_data_uri(const char* uri) {
    return uri != nullptr && std::strncmp(uri, "data:", 5) == 0;
}

std::expected<Bytes, std::string> decode_data_uri(const char* uri, const std::string& path) {
    const char* comma = std::strchr(uri, ',');
    if (comma == nullptr || std::string_view(uri, comma).find(";base64") == std::string_view::npos) {
        return fail(path, "a data: URI that is not base64");
    }
    Bytes out;
    std::uint32_t bits = 0;
    int count = 0;
    for (const char c : std::string_view(comma + 1)) {
        int value = -1;
        if (c >= 'A' && c <= 'Z') {
            value = c - 'A';
        } else if (c >= 'a' && c <= 'z') {
            value = c - 'a' + 26;
        } else if (c >= '0' && c <= '9') {
            value = c - '0' + 52;
        } else if (c == '+') {
            value = 62;
        } else if (c == '/') {
            value = 63;
        } else if (c == '=') {
            break;
        } else {
            return fail(path, "a damaged base64 data: URI");
        }
        bits = (bits << 6U) | static_cast<std::uint32_t>(value);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<std::uint8_t>(bits >> static_cast<unsigned>(count)));
        }
    }
    return out;
}

/// Fills every buffer's data. The returned bytes keep external and data: buffers alive for cgltf's accessors.
std::expected<std::vector<Bytes>, std::string> load_buffers(cgltf_data& data, const std::string& path,
                                                            const FileReader& read) {
    std::vector<Bytes> owned(data.buffers_count);
    for (cgltf_size i = 0; i < data.buffers_count; ++i) {
        cgltf_buffer& buffer = data.buffers[i];
        if (buffer.uri == nullptr) {
            if (i != 0 || data.bin == nullptr || data.bin_size < buffer.size) {
                return fail(path, "buffer " + std::to_string(i) + " has no data");
            }
            buffer.data = const_cast<void*>(data.bin);  // NOLINT(cppcoreguidelines-pro-type-const-cast): cgltf's API
            continue;
        }
        std::expected<Bytes, std::string> bytes;
        if (is_data_uri(buffer.uri)) {
            bytes = decode_data_uri(buffer.uri, path);
        } else {
            const auto file = resolve_uri(path, buffer.uri);
            if (!file) {
                return std::unexpected(file.error());
            }
            auto loaded = read(*file);
            if (!loaded) {
                return std::unexpected(loaded.error().message);
            }
            bytes = std::move(*loaded);
        }
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (bytes->size() < buffer.size) {
            return fail(path, "buffer " + std::to_string(i) + " is shorter than the file says");
        }
        owned[i] = std::move(*bytes);
        buffer.data = owned[i].data();
    }
    return owned;
}

std::string name_or(const char* name, const std::string& fallback) {
    return name != nullptr ? std::string(name) : fallback;
}

/// `components` floats per element, or an error naming `what`.
std::expected<std::vector<float>, std::string> floats(const cgltf_accessor& accessor, cgltf_size components,
                                                      const std::string& path, const std::string& what) {
    if (cgltf_num_components(accessor.type) != components) {
        return fail(path, what + " has the wrong number of components");
    }
    std::vector<float> out(accessor.count * components);
    if (cgltf_accessor_unpack_floats(&accessor, out.data(), out.size()) != out.size()) {
        return fail(path, what + " cannot be read");
    }
    if (!std::ranges::all_of(out, [](float v) { return std::isfinite(v); })) {
        return fail(path, what + " holds a value that is not a finite number");
    }
    return out;
}

engine_gpu::AddressMode address_of(cgltf_wrap_mode wrap) {
    switch (wrap) {
        case cgltf_wrap_mode_clamp_to_edge:
            return engine_gpu::AddressMode::ClampToEdge;
        case cgltf_wrap_mode_mirrored_repeat:
            return engine_gpu::AddressMode::MirrorRepeat;
        default:
            return engine_gpu::AddressMode::Repeat;
    }
}

SamplerSpec sampler_of(const cgltf_sampler* sampler) {
    SamplerSpec spec{.address_u = engine_gpu::AddressMode::Repeat, .address_v = engine_gpu::AddressMode::Repeat};
    if (sampler == nullptr) {
        return spec;
    }
    spec.address_u = address_of(sampler->wrap_s);
    spec.address_v = address_of(sampler->wrap_t);
    if (sampler->mag_filter == cgltf_filter_type_nearest) {
        spec.filter = engine_gpu::Filter::Nearest;
    }
    if (sampler->min_filter == cgltf_filter_type_nearest_mipmap_nearest ||
        sampler->min_filter == cgltf_filter_type_linear_mipmap_nearest) {
        spec.mip_filter = engine_gpu::Filter::Nearest;
    }
    return spec;
}

engine_api::Transform local_of(const cgltf_node& node) {
    engine_api::Transform local;
    if (node.has_matrix == 0) {
        if (node.has_translation != 0) {
            local.translation = {node.translation[0], node.translation[1], node.translation[2]};
        }
        if (node.has_rotation != 0) {
            local.rotation = {node.rotation[0], node.rotation[1], node.rotation[2], node.rotation[3]};
        }
        if (node.has_scale != 0) {
            local.scale = {node.scale[0], node.scale[1], node.scale[2]};
        }
        return local;
    }
    // Column major; decomposed because animation and commands work on translation, rotation, scale.
    const float* m = node.matrix;
    Vec3 x{m[0], m[1], m[2]};
    Vec3 y{m[4], m[5], m[6]};
    Vec3 z{m[8], m[9], m[10]};
    local.translation = {m[12], m[13], m[14]};
    local.scale = {coresdk_math::length(x), coresdk_math::length(y), coresdk_math::length(z)};
    if (coresdk_math::dot(coresdk_math::cross(x, y), z) < 0.0F) {
        local.scale.x = -local.scale.x;
    }
    x = coresdk_math::normalize_or(x * (local.scale.x < 0.0F ? -1.0F : 1.0F), {1.0F, 0.0F, 0.0F});
    y = coresdk_math::normalize_or(y, {0.0F, 1.0F, 0.0F});
    z = coresdk_math::normalize_or(z, {0.0F, 0.0F, 1.0F});
    const float trace = x.x + y.y + z.z;
    Quat q;
    if (trace > 0.0F) {
        const float s = std::sqrt(trace + 1.0F) * 2.0F;
        q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s / 4.0F};
    } else if (x.x > y.y && x.x > z.z) {
        const float s = std::sqrt(1.0F + x.x - y.y - z.z) * 2.0F;
        q = {s / 4.0F, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    } else if (y.y > z.z) {
        const float s = std::sqrt(1.0F + y.y - x.x - z.z) * 2.0F;
        q = {(y.x + x.y) / s, s / 4.0F, (z.y + y.z) / s, (z.x - x.z) / s};
    } else {
        const float s = std::sqrt(1.0F + z.z - x.x - y.y) * 2.0F;
        q = {(z.x + x.z) / s, (z.y + y.z) / s, s / 4.0F, (x.y - y.x) / s};
    }
    local.rotation = q;
    return local;
}

/// Without normals glTF asks for flat shading: every triangle gets its own vertices.
void flatten(MeshAsset& mesh) {
    std::vector<Vertex> vertices;
    std::vector<SkinWeights> skin;
    vertices.reserve(mesh.indices.size());
    for (std::size_t t = 0; t < mesh.indices.size(); t += 3) {
        std::array<Vertex, 3> corner{};
        for (std::size_t i = 0; i < 3; ++i) {
            corner[i] = mesh.vertices[mesh.indices[t + i]];
            if (!mesh.skin.empty()) {
                skin.push_back(mesh.skin[mesh.indices[t + i]]);
            }
        }
        const auto at = [](const Vertex& v) { return Vec3{v.position[0], v.position[1], v.position[2]}; };
        const Vec3 n = coresdk_math::normalize_or(
            coresdk_math::cross(at(corner[1]) - at(corner[0]), at(corner[2]) - at(corner[0])), {0.0F, 1.0F, 0.0F});
        for (Vertex& v : corner) {
            v.normal = {n.x, n.y, n.z};
            vertices.push_back(v);
        }
    }
    mesh.vertices = std::move(vertices);
    mesh.skin = std::move(skin);
    for (std::size_t i = 0; i < mesh.indices.size(); ++i) {
        mesh.indices[i] = static_cast<std::uint32_t>(i);
    }
}

class Importer {
public:
    Importer(cgltf_data& data, const std::string& path, ImportedModel& out)
        : data_(data), path_(path), out_(out), textures_(data.images_count) {}

    std::expected<void, std::string> run() {
        for (cgltf_size i = 0; i < data_.materials_count; ++i) {
            auto made = material(data_.materials[i], i);
            if (!made) {
                return std::unexpected(made.error());
            }
            materials_.push_back(std::move(*made));
        }
        ModelData& model = *out_.model;
        model.nodes.resize(data_.nodes_count);
        for (cgltf_size i = 0; i < data_.nodes_count; ++i) {
            if (auto done = node(data_.nodes[i], i, model.nodes[i]); !done) {
                return done;
            }
        }
        if (data_.scenes_count == 0) {
            return fail(path_, "the file has no scene");
        }
        const cgltf_scene& scene = data_.scenes[0];
        model.scene_name = name_or(scene.name, "Scene0");
        for (cgltf_size i = 0; i < scene.nodes_count; ++i) {
            model.roots.push_back(static_cast<std::uint32_t>(cgltf_node_index(&data_, scene.nodes[i])));
        }
        if (auto done = skins(); !done) {
            return done;
        }
        if (auto done = check_skinned(); !done) {
            return done;
        }
        return animations();
    }

private:
    // Only for images inside the file: one in a file of its own is a texture asset of its own.
    std::expected<Bytes, std::string> image_bytes(const cgltf_image& image) {
        if (image.uri != nullptr) {
            return decode_data_uri(image.uri, path_);
        }
        const cgltf_buffer_view* view = image.buffer_view;
        if (view == nullptr || view->buffer->data == nullptr || view->offset + view->size > view->buffer->size) {
            return fail(path_, "an image has no data");
        }
        const auto* start = static_cast<const std::uint8_t*>(view->buffer->data) + view->offset;
        return Bytes(start, start + view->size);
    }

    std::expected<TextureRef, std::string> texture(const cgltf_texture_view& view) {
        if (view.texture == nullptr) {
            return TextureRef{};
        }
        const cgltf_image* image = view.texture->image;
        if (image == nullptr) {
            return fail(path_, "a texture has no PNG or JPEG image");
        }
        if (view.texcoord != 0 || view.has_transform != 0) {
            return fail(path_, "a texture uses a second UV set or KHR_texture_transform, which is not supported");
        }
        const cgltf_size index = cgltf_image_index(&data_, image);
        if (textures_[index] == nullptr && image->uri != nullptr && !is_data_uri(image->uri)) {
            // A file beside the model is its own asset: the server loads it once however many models name it.
            auto resolved = resolve_uri(path_, image->uri);
            if (!resolved) {
                return std::unexpected(resolved.error());
            }
            textures_[index] = std::make_shared<TextureAsset>();
            textures_[index]->path = std::move(*resolved);
            out_.model->textures.push_back(textures_[index]);
        }
        if (textures_[index] == nullptr) {
            const auto bytes = image_bytes(*image);
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            const std::string label = path_ + " image " + std::to_string(index);
            std::string warning;
            auto decoded = decode_texture(*bytes, label, warning);
            if (!decoded) {
                return std::unexpected(decoded.error());
            }
            if (!warning.empty()) {
                out_.warnings.push_back(warning);
            }
            textures_[index] = std::move(*decoded);
            out_.model->textures.push_back(textures_[index]);
        }
        return TextureRef{.texture = textures_[index], .sampler = sampler_of(view.texture->sampler)};
    }

    std::expected<std::shared_ptr<MaterialAsset>, std::string> material(const cgltf_material& source,
                                                                        cgltf_size index) {
        auto out = std::make_shared<MaterialAsset>();
        out->name = name_or(source.name, "");
        const std::string what = "material `" + name_or(source.name, std::to_string(index)) + "`";
        if (source.normal_texture.texture != nullptr || source.occlusion_texture.texture != nullptr ||
            (source.has_pbr_metallic_roughness != 0 &&
             source.pbr_metallic_roughness.metallic_roughness_texture.texture != nullptr)) {
            return fail(path_, what +
                                   " has a normal, occlusion or metallic-roughness texture, which the engine does not "
                                   "draw; remove it or bake it into the base color");
        }
        // glTF's defaults, for a material without the block.
        out->metallic = 1.0F;
        out->roughness = 1.0F;
        if (source.has_pbr_metallic_roughness != 0) {
            const cgltf_pbr_metallic_roughness& pbr = source.pbr_metallic_roughness;
            std::ranges::copy(pbr.base_color_factor, out->base_color.begin());
            out->metallic = pbr.metallic_factor;
            out->roughness = pbr.roughness_factor;
            auto base = texture(pbr.base_color_texture);
            if (!base) {
                return std::unexpected(base.error());
            }
            out->base_texture = std::move(*base);
        }
        const float strength = source.has_emissive_strength != 0 ? source.emissive_strength.emissive_strength : 1.0F;
        for (std::size_t i = 0; i < 3; ++i) {
            out->emissive[i] = source.emissive_factor[i] * strength;
        }
        auto emissive = texture(source.emissive_texture);
        if (!emissive) {
            return std::unexpected(emissive.error());
        }
        out->emissive_texture = std::move(*emissive);
        out->alpha_mode = source.alpha_mode == cgltf_alpha_mode_blend  ? AlphaMode::Blend
                          : source.alpha_mode == cgltf_alpha_mode_mask ? AlphaMode::Mask
                                                                       : AlphaMode::Opaque;
        out->alpha_cutoff = source.alpha_cutoff;
        out->double_sided = source.double_sided != 0;
        return out;
    }

    std::expected<void, std::string> node(const cgltf_node& source, cgltf_size index, ModelNode& out) {
        out.name = name_or(source.name, "GltfNode" + std::to_string(index));
        out.local = local_of(source);
        for (cgltf_size i = 0; i < source.children_count; ++i) {
            out.children.push_back(static_cast<std::uint32_t>(cgltf_node_index(&data_, source.children[i])));
        }
        if (source.mesh == nullptr) {
            return {};
        }
        const std::string mesh_name = name_or(source.mesh->name, "Mesh");
        for (cgltf_size i = 0; i < source.mesh->primitives_count; ++i) {
            const cgltf_primitive& primitive_source = source.mesh->primitives[i];
            auto made = primitive(primitive_source, "node `" + out.name + "`, mesh `" + mesh_name + "`");
            if (!made) {
                return std::unexpected(made.error());
            }
            const cgltf_material* used = primitive_source.material;
            made->name = used != nullptr && used->name != nullptr ? mesh_name + "." + used->name : mesh_name;
            if (source.skin != nullptr) {
                if (made->mesh->skin.empty()) {
                    return fail(path_, "node `" + out.name + "` has a skin but its mesh has no joints and weights");
                }
                made->skin = static_cast<int>(cgltf_skin_index(&data_, source.skin));
            }
            out.primitives.push_back(std::move(*made));
        }
        return {};
    }

    std::shared_ptr<MaterialAsset> default_material() {
        if (default_material_ == nullptr) {
            default_material_ = std::make_shared<MaterialAsset>();
            default_material_->metallic = 1.0F;
            default_material_->roughness = 1.0F;
        }
        return default_material_;
    }

    std::expected<ModelPrimitive, std::string> primitive(const cgltf_primitive& source, const std::string& where) {
        if (source.type != cgltf_primitive_type_triangles) {
            return fail(path_, where + ": only triangle lists are supported (export with triangles)");
        }
        if (source.targets_count > 0) {
            return fail(path_, where + ": morph targets are not supported");
        }
        if (source.has_draco_mesh_compression != 0) {
            return fail(path_, where + ": Draco compression is not supported");
        }
        const cgltf_accessor* position = nullptr;
        const cgltf_accessor* normal = nullptr;
        const cgltf_accessor* uv = nullptr;
        const cgltf_accessor* color = nullptr;
        const cgltf_accessor* joints = nullptr;
        const cgltf_accessor* weights = nullptr;
        for (cgltf_size i = 0; i < source.attributes_count; ++i) {
            const cgltf_attribute& attribute = source.attributes[i];
            if (attribute.index != 0) {
                continue;
            }
            switch (attribute.type) {
                case cgltf_attribute_type_position:
                    position = attribute.data;
                    break;
                case cgltf_attribute_type_normal:
                    normal = attribute.data;
                    break;
                case cgltf_attribute_type_texcoord:
                    uv = attribute.data;
                    break;
                case cgltf_attribute_type_color:
                    color = attribute.data;
                    break;
                case cgltf_attribute_type_joints:
                    joints = attribute.data;
                    break;
                case cgltf_attribute_type_weights:
                    weights = attribute.data;
                    break;
                default:
                    break;  // tangents: only normal maps would need them
            }
        }
        if (position == nullptr) {
            return fail(path_, where + " has no positions");
        }
        const cgltf_size count = position->count;
        for (const cgltf_accessor* other : {normal, uv, color, joints, weights}) {
            if (other != nullptr && other->count != count) {
                return fail(path_, where + ": the vertex attributes have different lengths");
            }
        }
        if ((joints == nullptr) != (weights == nullptr)) {
            return fail(path_, where + " has joints without weights or weights without joints");
        }
        auto mesh = std::make_shared<MeshAsset>();
        mesh->vertices.resize(count);
        // Copies `size` floats per vertex of an attribute into the member `field` picks.
        const auto fill = [&](const cgltf_accessor* from, cgltf_size size, const char* what,
                              auto field) -> std::expected<void, std::string> {
            if (from == nullptr) {
                return {};
            }
            const auto values = floats(*from, size, path_, where + " " + what);
            if (!values) {
                return std::unexpected(values.error());
            }
            for (cgltf_size v = 0; v < count; ++v) {
                std::copy_n(&(*values)[v * size], size, field(mesh->vertices[v]).begin());
            }
            return {};
        };
        for (const auto& done : {fill(position, 3, "positions", [](Vertex& v) -> auto& { return v.position; }),
                                 fill(normal, 3, "normals", [](Vertex& v) -> auto& { return v.normal; }),
                                 fill(uv, 2, "UVs", [](Vertex& v) -> auto& { return v.uv; }),
                                 fill(color, color != nullptr && color->type == cgltf_type_vec3 ? 3 : 4,
                                      "vertex colors", [](Vertex& v) -> auto& { return v.color; })}) {
            if (!done) {
                return std::unexpected(done.error());
            }
        }
        if (joints != nullptr) {
            const auto values = floats(*weights, 4, path_, where + " weights");
            if (!values) {
                return std::unexpected(values.error());
            }
            mesh->skin.resize(count);
            for (cgltf_size v = 0; v < count; ++v) {
                std::array<cgltf_uint, 4> read{};
                if (cgltf_accessor_read_uint(joints, v, read.data(), 4) == 0) {
                    return fail(path_, where + " joints cannot be read");
                }
                for (std::size_t i = 0; i < 4; ++i) {
                    mesh->skin[v].joints[i] = static_cast<std::uint16_t>(read[i]);
                    mesh->skin[v].weights[i] = (*values)[(v * 4) + i];
                }
            }
        }
        const cgltf_size index_count = source.indices != nullptr ? source.indices->count : count;
        if (index_count % 3 != 0) {
            return fail(path_, where + ": the number of indices is not a multiple of 3");
        }
        mesh->indices.resize(index_count);
        for (cgltf_size i = 0; i < index_count; ++i) {
            const cgltf_size index = source.indices != nullptr ? cgltf_accessor_read_index(source.indices, i) : i;
            if (index >= count) {
                return fail(path_, where + " has an index past the last vertex");
            }
            mesh->indices[i] = static_cast<std::uint32_t>(index);
        }
        if (normal == nullptr) {
            flatten(*mesh);
        }
        ModelPrimitive out;
        out.material =
            source.material != nullptr ? materials_[cgltf_material_index(&data_, source.material)] : default_material();
        out.mesh = std::move(mesh);
        return out;
    }

    std::expected<void, std::string> skins() {
        for (cgltf_size i = 0; i < data_.skins_count; ++i) {
            const cgltf_skin& source = data_.skins[i];
            ModelSkin skin;
            for (cgltf_size j = 0; j < source.joints_count; ++j) {
                skin.joints.push_back(static_cast<std::uint32_t>(cgltf_node_index(&data_, source.joints[j])));
            }
            skin.inverse_bind.assign(source.joints_count, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
            if (const cgltf_accessor* bind = source.inverse_bind_matrices) {
                const auto values = floats(*bind, 16, path_, "a skin's inverse bind matrices");
                if (!values || bind->count < source.joints_count) {
                    return fail(path_, "a skin's inverse bind matrices cannot be read");
                }
                for (cgltf_size j = 0; j < source.joints_count; ++j) {
                    std::copy_n(&(*values)[j * 16], 16, skin.inverse_bind[j].begin());
                }
            }
            out_.model->skins.push_back(std::move(skin));
        }
        return {};
    }

    /// Every vertex of a skinned mesh names joints its skin has, with weights that sum to 1.
    std::expected<void, std::string> check_skinned() {
        ModelData& model = *out_.model;
        for (ModelNode& node : model.nodes) {
            for (ModelPrimitive& primitive : node.primitives) {
                if (primitive.skin < 0) {
                    continue;
                }
                const ModelSkin& skin = model.skins[static_cast<std::size_t>(primitive.skin)];
                if (skin.joints.size() > max_skin_joints) {
                    return fail(path_, "a skin has " + std::to_string(skin.joints.size()) + " joints; at most " +
                                           std::to_string(max_skin_joints) + " can be drawn");
                }
                auto checked = std::make_shared<MeshAsset>(*primitive.mesh);
                checked->id = next_asset_id();
                for (SkinWeights& weights : checked->skin) {
                    float total = 0.0F;
                    for (std::size_t i = 0; i < 4; ++i) {
                        if (weights.weights[i] == 0.0F) {
                            weights.joints[i] = 0;
                        } else if (weights.joints[i] >= skin.joints.size()) {
                            return fail(path_, "a vertex names a joint its skin does not have");
                        }
                        total += weights.weights[i];
                    }
                    if (total > 0.0F) {
                        for (float& weight : weights.weights) {
                            weight /= total;
                        }
                    } else {
                        weights.weights = {1.0F, 0.0F, 0.0F, 0.0F};
                    }
                }
                primitive.mesh = std::move(checked);
            }
        }
        return {};
    }

    std::expected<void, std::string> animations() {
        std::map<std::string, ModelAnimation> named;
        for (cgltf_size i = 0; i < data_.animations_count; ++i) {
            const cgltf_animation& source = data_.animations[i];
            if (source.name == nullptr) {
                continue;  // only named clips can be asked for
            }
            auto made = animation(source);
            if (!made) {
                return std::unexpected(made.error());
            }
            named.insert_or_assign(source.name, std::move(*made));
        }
        for (auto& [name, clip] : named) {
            out_.model->animations.push_back(std::move(clip));
        }
        return {};
    }

    std::expected<ModelAnimation, std::string> animation(const cgltf_animation& source) {
        ModelAnimation out{.name = source.name};
        const std::string what = "animation `" + out.name + "`";
        for (cgltf_size i = 0; i < source.channels_count; ++i) {
            const cgltf_animation_channel& channel = source.channels[i];
            if (channel.target_node == nullptr || channel.target_path == cgltf_animation_path_type_weights ||
                channel.target_path == cgltf_animation_path_type_invalid) {
                continue;  // morph weights (targets are refused with the mesh) and paths glTF does not define
            }
            const cgltf_animation_sampler& sampler = *channel.sampler;
            AnimationChannel made{.node = static_cast<std::uint32_t>(cgltf_node_index(&data_, channel.target_node))};
            const bool rotation = channel.target_path == cgltf_animation_path_type_rotation;
            made.path = rotation                                                 ? AnimationPath::Rotation
                        : channel.target_path == cgltf_animation_path_type_scale ? AnimationPath::Scale
                                                                                 : AnimationPath::Translation;
            made.interpolation = sampler.interpolation == cgltf_interpolation_type_step ? Interpolation::Step
                                 : sampler.interpolation == cgltf_interpolation_type_cubic_spline
                                     ? Interpolation::CubicSpline
                                     : Interpolation::Linear;
            const auto times = floats(*sampler.input, 1, path_, what + " times");
            if (!times) {
                return std::unexpected(times.error());
            }
            made.times = *times;
            const std::size_t width = rotation ? 4 : 3;
            // Quaternions may be stored as normalized integers; unpacking turns them into floats.
            const auto values = floats(*sampler.output, width, path_, what + " values");
            if (!values) {
                return std::unexpected(values.error());
            }
            const std::size_t per_key = made.interpolation == Interpolation::CubicSpline ? 3 : 1;
            if (made.times.empty() || values->size() != made.times.size() * per_key * width ||
                !std::ranges::is_sorted(made.times)) {
                return fail(path_, what + " has keys that do not match its times");
            }
            made.values.resize(made.times.size() * per_key);
            for (std::size_t v = 0; v < made.values.size(); ++v) {
                std::copy_n(&(*values)[v * width], width, made.values[v].begin());
            }
            // A curve of one key is a constant over all time (Bevy's), so it does not lengthen the clip.
            if (made.times.size() > 1) {
                out.duration = std::max(out.duration, made.times.back());
            }
            out.channels.push_back(std::move(made));
        }
        return out;
    }

    cgltf_data& data_;
    const std::string& path_;
    ImportedModel& out_;
    std::vector<std::shared_ptr<TextureAsset>> textures_;
    std::vector<std::shared_ptr<MaterialAsset>> materials_;
    std::shared_ptr<MaterialAsset> default_material_;
};

}  // namespace

std::expected<std::vector<std::string>, std::string> gltf_dependencies(std::span<const std::uint8_t> file,
                                                                       const std::string& path) {
    const auto data = parse(file, path);
    if (!data) {
        return std::unexpected(data.error());
    }
    std::vector<std::string> out;
    std::vector<const char*> uris;
    uris.reserve((*data)->buffers_count);
    for (cgltf_size i = 0; i < (*data)->buffers_count; ++i) {
        uris.push_back((*data)->buffers[i].uri);
    }
    for (const char* uri : uris) {
        if (uri == nullptr || is_data_uri(uri)) {
            continue;
        }
        auto resolved = resolve_uri(path, uri);
        if (!resolved) {
            return std::unexpected(resolved.error());
        }
        if (std::ranges::find(out, *resolved) == out.end()) {
            out.push_back(std::move(*resolved));
        }
    }
    return out;
}

std::expected<ImportedModel, std::string> import_gltf(std::span<const std::uint8_t> file, const std::string& path,
                                                      const FileReader& read) {
    auto data = parse(file, path);
    if (!data) {
        return std::unexpected(data.error());
    }
    for (cgltf_size i = 0; i < (*data)->extensions_required_count; ++i) {
        const std::string_view required = (*data)->extensions_required[i];
        if (required != emissive_strength_extension) {
            return fail(path, "it requires the glTF extension " + std::string(required) + ", which is not supported");
        }
    }
    const auto buffers = load_buffers(**data, path, read);
    if (!buffers) {
        return std::unexpected(buffers.error());
    }
    if (const cgltf_result valid = cgltf_validate(data->get()); valid != cgltf_result_success) {
        return fail(path, result_text(valid));
    }
    ImportedModel out{.model = std::make_shared<ModelData>()};
    Importer importer(**data, path, out);
    if (auto done = importer.run(); !done) {
        return std::unexpected(done.error());
    }
    return out;
}

}  // namespace retreat::engine_assets
