#include "retreat_engine_assets/asset_server.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

#include "retreat_engine_core/asset_paths.hpp"

namespace retreat::engine_assets {

FileReader folder_reader(std::string folder) {
    return [folder = std::move(folder)](const std::string& path) -> std::expected<Bytes, ReadError> {
        std::filesystem::path file(path);
        if (path.starts_with(engine_core::licensed_prefix) || file.is_relative()) {
            const std::filesystem::path assets(folder);
            const std::filesystem::path licensed = engine_core::folder_beside(assets, engine_core::licensed_folder);
            file = engine_core::asset_file_path(assets.generic_string(), licensed.generic_string(), path);
        }
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            std::error_code ignored;
            return std::unexpected(
                ReadError("cannot read the file " + file.generic_string(), !std::filesystem::exists(file, ignored)));
        }
        // One read of the whole file: a byte-by-byte iterator took 70% of a model load in a debug build.
        in.seekg(0, std::ios::end);
        const std::streamoff size = in.tellg();
        in.seekg(0, std::ios::beg);
        Bytes bytes(size > 0 ? static_cast<std::size_t>(size) : 0);
        in.read(reinterpret_cast<char*>(bytes.data()),
                static_cast<std::streamsize>(
                    bytes.size()));  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): istream reads chars
        if (in.bad() || size < 0 || in.gcount() != static_cast<std::streamsize>(bytes.size())) {
            return std::unexpected(ReadError("cannot read the file " + file.generic_string(), false));
        }
        return bytes;
    };
}

namespace {

AssetResult load_unchecked(const AssetRequest& request, const FileReader& read) {
    AssetResult result{.ticket = request.ticket, .loaded = std::unexpected(std::string())};
    const auto bytes = read(request.path);
    if (!bytes) {
        result.loaded = std::unexpected(bytes.error().message);
        result.missing = bytes.error().missing;
        return result;
    }
    if (request.kind == AssetKind::Prefab) {
        auto prefab = parse_prefab_file(*bytes);
        if (!prefab) {
            result.loaded = std::unexpected("`" + request.path + "`: " + prefab.error());
            return result;
        }
        result.loaded = std::move(*prefab);
        return result;
    }
    if (request.kind == AssetKind::Model) {
        auto model = import_gltf(*bytes, request.path, read);
        if (!model) {
            result.loaded = std::unexpected(model.error());
            return result;
        }
        result.warnings = std::move(model->warnings);
        result.loaded = std::move(*model);
        return result;
    }
    std::string warning;
    auto texture = decode_texture(*bytes, request.path, warning);
    if (!texture) {
        result.loaded = std::unexpected(texture.error());
        return result;
    }
    if (!warning.empty()) {
        result.warnings.push_back(std::move(warning));
    }
    result.loaded = std::move(*texture);
    return result;
}

}  // namespace

// A file can claim sizes no memory holds: that is this asset's failure, not the app's.
AssetResult load_asset(const AssetRequest& request, const FileReader& read) {
    try {
        return load_unchecked(request, read);
    } catch (const std::exception& error) {
        return {.ticket = request.ticket,
                .loaded = std::unexpected("`" + request.path + "`: cannot be loaded (" + error.what() + ")")};
    }
}

void SyncAssetBackend::start(AssetRequest request) {
    queued_.push_back(std::move(request));
}

std::vector<AssetResult> SyncAssetBackend::poll() {
    std::vector<AssetResult> done;
    for (const AssetRequest& request : std::exchange(queued_, {})) {
        done.push_back(load_asset(request, read_));
    }
    return done;
}

AssetState loaded_state(const ModelSlot& slot, std::string& error) {
    if (slot.state != AssetState::Ready) {
        error = slot.error;
        return slot.state;
    }
    for (const std::shared_ptr<TextureAsset>& texture : slot.data->textures) {
        if (texture->state == AssetState::Failed) {
            error = texture->error;
            return AssetState::Failed;
        }
        if (texture->state == AssetState::Loading) {
            return AssetState::Loading;
        }
    }
    return AssetState::Ready;
}

std::size_t AssetServer::loaded_prefab_count() const {
    return static_cast<std::size_t>(std::ranges::count_if(prefabs_, [](const auto& entry) {
        const auto slot = entry.second.lock();
        return slot != nullptr && slot->state == AssetState::Ready;
    }));
}

std::shared_ptr<PrefabSlot> AssetServer::request_prefab(const std::string& path) {
    // Every placement of one file shares its load; a failed one is tried again.
    if (auto shared = prefabs_[path].lock(); shared != nullptr && shared->state != AssetState::Failed) {
        return shared;
    }
    auto slot = std::make_shared<PrefabSlot>();
    prefabs_[path] = slot;
    slot->path = path;
    const std::uint64_t ticket = ++last_ticket_;
    loading_.emplace(ticket, slot);
    backend_->start({.ticket = ticket, .kind = AssetKind::Prefab, .path = path});
    return slot;
}

std::shared_ptr<ModelSlot> AssetServer::request_model(const std::string& path, ModelUse use) {
    const std::string key = use == ModelUse::PrefabPart ? "prefab\x1f" + path : path;
    if (const auto loaded = models_[key].lock()) {
        auto slot = std::make_shared<ModelSlot>();
        slot->state = AssetState::Ready;
        slot->path = path;
        slot->data = loaded;
        return slot;
    }
    if (auto running = loading_models_[key].lock()) {
        return running;
    }
    auto slot = std::make_shared<ModelSlot>();
    slot->path = path;
    slot->use = use;
    loading_models_[key] = slot;
    const std::uint64_t ticket = ++last_ticket_;
    loading_.emplace(ticket, slot);
    backend_->start({.ticket = ticket, .kind = AssetKind::Model, .path = path});
    return slot;
}

std::shared_ptr<TextureAsset> AssetServer::request_texture(const std::string& path) {
    if (auto cached = textures_[path].lock(); cached != nullptr && cached->state != AssetState::Failed) {
        return cached;
    }
    auto texture = std::make_shared<TextureAsset>();
    texture->path = path;
    textures_[path] = texture;
    const std::uint64_t ticket = ++last_ticket_;
    loading_.emplace(ticket, texture);
    backend_->start({.ticket = ticket, .kind = AssetKind::Texture, .path = path});
    return texture;
}

std::vector<std::string> AssetServer::texture_paths() const {
    std::vector<std::string> paths;
    for (const auto& [path, texture] : textures_) {
        if (!texture.expired()) {
            paths.push_back(path);
        }
    }
    return paths;
}

std::shared_ptr<TextureAsset> AssetServer::held_texture(const std::string& path) const {
    const auto found = textures_.find(path);
    return found != textures_.end() ? found->second.lock() : nullptr;
}

void AssetServer::reload_texture(const std::string& path) {
    const std::shared_ptr<TextureAsset> texture = held_texture(path);
    if (texture == nullptr) {
        return;
    }
    if (texture->state == AssetState::Loading) {
        reload_after_load_.insert(path);
        return;
    }
    const std::uint64_t ticket = ++last_ticket_;
    loading_.emplace(ticket, texture);
    backend_->start({.ticket = ticket, .kind = AssetKind::Texture, .path = path});
}

void AssetServer::finish_model(ModelSlot& slot, AssetResult& result) {
    const std::string key = slot.use == ModelUse::PrefabPart ? "prefab\x1f" + slot.path : slot.path;
    loading_models_.erase(key);
    if (!result.loaded) {
        slot.state = AssetState::Failed;
        slot.error = result.loaded.error();
        return;
    }
    const std::shared_ptr<ModelData> model = std::get<ImportedModel>(*result.loaded).model;
    // A texture file beside the model is requested on its own, so it is read, decoded and uploaded once.
    for (std::shared_ptr<TextureAsset>& texture : model->textures) {
        if (texture->path.empty() || texture->state != AssetState::Loading) {
            continue;
        }
        std::shared_ptr<TextureAsset> shared = request_texture(texture->path);
        for (const ModelNode& node : model->nodes) {
            for (const ModelPrimitive& primitive : node.primitives) {
                for (TextureRef* ref : {&primitive.material->base_texture, &primitive.material->emissive_texture}) {
                    if (ref->texture == texture) {
                        ref->texture = shared;
                    }
                }
            }
        }
        texture = std::move(shared);
    }
    if (slot.use == ModelUse::PrefabPart) {
        // The materials were imported for this use alone, and are not published yet.
        for (const ModelNode& node : model->nodes) {
            for (const ModelPrimitive& primitive : node.primitives) {
                for (TextureRef* ref : {&primitive.material->base_texture, &primitive.material->emissive_texture}) {
                    ref->sampler = {.filter = engine_gpu::Filter::Linear,
                                    .mip_filter = engine_gpu::Filter::Linear,
                                    .address_u = engine_gpu::AddressMode::Repeat,
                                    .address_v = engine_gpu::AddressMode::Repeat,
                                    .anisotropy = prefab_anisotropy};
                }
            }
        }
    }
    slot.data = model;
    slot.state = AssetState::Ready;
    models_[key] = model;
}

std::vector<std::string> AssetServer::update() {
    std::vector<std::string> warnings;
    for (const std::string& path : std::exchange(reload_after_load_, {})) {
        reload_texture(path);
    }
    for (AssetResult& result : backend_->poll()) {
        const auto found = loading_.find(result.ticket);
        if (found == loading_.end()) {
            continue;
        }
        warnings.insert(warnings.end(), result.warnings.begin(), result.warnings.end());
        if (const auto* model = std::get_if<std::shared_ptr<ModelSlot>>(&found->second)) {
            finish_model(**model, result);
        } else if (const auto* prefab = std::get_if<std::shared_ptr<PrefabSlot>>(&found->second)) {
            PrefabSlot& slot = **prefab;
            if (result.loaded) {
                slot.file = std::move(std::get<PrefabFile>(*result.loaded));
                slot.state = AssetState::Ready;
            } else {
                slot.state = AssetState::Failed;
                slot.error = result.loaded.error();
                slot.missing = result.missing;
            }
        } else {
            TextureAsset& texture = *std::get<std::shared_ptr<TextureAsset>>(found->second);
            if (result.loaded) {
                const auto& decoded = std::get<std::shared_ptr<TextureAsset>>(*result.loaded);
                texture.levels = std::move(decoded->levels);
                texture.state = AssetState::Ready;
                ++texture.version;
            } else if (texture.state == AssetState::Ready) {
                warnings.push_back(result.loaded.error() + " (the texture already loaded stays)");
            } else {
                texture.state = AssetState::Failed;
                texture.error = result.loaded.error();
            }
        }
        loading_.erase(found);
    }
    return warnings;
}

}  // namespace retreat::engine_assets
