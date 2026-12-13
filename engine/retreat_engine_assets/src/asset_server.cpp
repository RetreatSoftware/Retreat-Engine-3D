#include "retreat_engine_assets/asset_server.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace retreat::engine_assets {

FileReader folder_reader(std::string folder) {
    return [folder = std::move(folder)](const std::string& path) -> std::expected<Bytes, std::string> {
        std::filesystem::path file(path);
        if (file.is_relative()) {
            file = std::filesystem::path(folder) / file;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            return std::unexpected("cannot read the file " + file.generic_string());
        }
        return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
}

namespace {

AssetResult load_unchecked(const AssetRequest& request, const FileReader& read) {
    AssetResult result{.ticket = request.ticket, .loaded = std::unexpected(std::string())};
    const auto bytes = read(request.path);
    if (!bytes) {
        result.loaded = std::unexpected(bytes.error());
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

std::shared_ptr<ModelSlot> AssetServer::request_model(const std::string& path) {
    if (const auto loaded = models_[path].lock()) {
        auto slot = std::make_shared<ModelSlot>();
        slot->state = AssetState::Ready;
        slot->path = path;
        slot->data = loaded;
        return slot;
    }
    if (auto running = loading_models_[path].lock()) {
        return running;
    }
    auto slot = std::make_shared<ModelSlot>();
    slot->path = path;
    loading_models_[path] = slot;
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

void AssetServer::finish_model(ModelSlot& slot, AssetResult& result) {
    loading_models_.erase(slot.path);
    if (!result.loaded) {
        slot.state = AssetState::Failed;
        slot.error = result.loaded.error();
        return;
    }
    const std::shared_ptr<ModelData> model = std::get<ImportedModel>(*result.loaded).model;
    // A texture file that several models use is held (and uploaded) once.
    for (std::shared_ptr<TextureAsset>& texture : model->textures) {
        if (texture->path.empty()) {
            continue;
        }
        const auto cached = textures_[texture->path].lock();
        if (cached == nullptr || cached->state != AssetState::Ready) {
            textures_[texture->path] = texture;
            continue;
        }
        for (const ModelNode& node : model->nodes) {
            for (const ModelPrimitive& primitive : node.primitives) {
                for (TextureRef* ref : {&primitive.material->base_texture, &primitive.material->emissive_texture}) {
                    if (ref->texture == texture) {
                        ref->texture = cached;
                    }
                }
            }
        }
        texture = cached;
    }
    slot.data = model;
    slot.state = AssetState::Ready;
    models_[slot.path] = model;
}

std::vector<std::string> AssetServer::update() {
    std::vector<std::string> warnings;
    for (AssetResult& result : backend_->poll()) {
        const auto found = loading_.find(result.ticket);
        if (found == loading_.end()) {
            continue;
        }
        warnings.insert(warnings.end(), result.warnings.begin(), result.warnings.end());
        if (const auto* model = std::get_if<std::shared_ptr<ModelSlot>>(&found->second)) {
            finish_model(**model, result);
        } else {
            TextureAsset& texture = *std::get<std::shared_ptr<TextureAsset>>(found->second);
            if (result.loaded) {
                const auto& decoded = std::get<std::shared_ptr<TextureAsset>>(*result.loaded);
                texture.levels = std::move(decoded->levels);
                texture.state = AssetState::Ready;
                ++texture.version;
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
