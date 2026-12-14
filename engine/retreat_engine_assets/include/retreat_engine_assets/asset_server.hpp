// Loading without blocking a frame: the platform's AssetBackend does the work (a thread natively, fetch in the
// browser), the AssetServer resource hands out and caches the results by path. The caches hold weak pointers only:
// an asset lives as long as an entity (or a load) uses it.
#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "retreat_engine_assets/asset_path.hpp"
#include "retreat_engine_assets/loading.hpp"
#include "retreat_engine_assets/prefab_file.hpp"

namespace retreat::engine_assets {

enum class AssetKind : std::uint8_t { Model, Texture, Prefab };

/// Prefab parts sample their textures trilinear with 16x anisotropy and repeating (Rust `prefab_texture_sampler`), so
/// the same file loads separately for `model.spawn` and for a prefab.
enum class ModelUse : std::uint8_t { Model, PrefabPart };

struct AssetRequest {
    std::uint64_t ticket = 0;
    AssetKind kind = AssetKind::Model;
    std::string path{};
};

struct AssetResult {
    std::uint64_t ticket = 0;
    std::expected<std::variant<ImportedModel, std::shared_ptr<TextureAsset>, PrefabFile>, std::string> loaded;
    /// The requested file itself does not exist.
    bool missing = false;
    std::vector<std::string> warnings{};
};

class AssetBackend {
public:
    AssetBackend() = default;
    AssetBackend(const AssetBackend&) = delete;
    AssetBackend& operator=(const AssetBackend&) = delete;
    AssetBackend(AssetBackend&&) = delete;
    AssetBackend& operator=(AssetBackend&&) = delete;
    virtual ~AssetBackend() = default;

    virtual void start(AssetRequest request) = 0;
    /// The loads that finished since the last call. Called once per frame.
    [[nodiscard]] virtual std::vector<AssetResult> poll() = 0;
};

/// Reads and imports one asset (what every backend runs once the bytes are reachable through `read`).
[[nodiscard]] AssetResult load_asset(const AssetRequest& request, const FileReader& read);

/// Reads files from disk: relative paths start in `folder`, absolute paths are taken as they are.
[[nodiscard]] FileReader folder_reader(std::string folder);

/// Loads inline on the next poll (tests, and apps without a loader thread).
class SyncAssetBackend : public AssetBackend {
public:
    explicit SyncAssetBackend(FileReader read) : read_(std::move(read)) {}
    void start(AssetRequest request) override;
    [[nodiscard]] std::vector<AssetResult> poll() override;

private:
    FileReader read_;
    std::vector<AssetRequest> queued_;
};

/// One model being loaded.
struct ModelSlot {
    AssetState state = AssetState::Loading;
    std::string path{};
    std::string error{};
    ModelUse use = ModelUse::Model;
    std::shared_ptr<const ModelData> data{};
};

/// One prefab file being loaded (its part models are requested by whoever asked).
struct PrefabSlot {
    AssetState state = AssetState::Loading;
    std::string path{};
    std::string error{};
    bool missing = false;
    PrefabFile file{};
};

/// Whether a model and every texture it uses is there: what "loaded" means for a command that waits for it. `error` is
/// set when the answer is Failed.
[[nodiscard]] AssetState loaded_state(const ModelSlot& slot, std::string& error);

/// A resource.
class AssetServer {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
public:
    AssetServer(std::unique_ptr<AssetBackend> backend, bool has_file_system)
        : backend_(std::move(backend)), has_file_system_(has_file_system) {}

    [[nodiscard]] bool has_file_system() const {
        return has_file_system_;
    }

    [[nodiscard]] std::shared_ptr<ModelSlot> request_model(const std::string& path, ModelUse use = ModelUse::Model);
    [[nodiscard]] std::shared_ptr<PrefabSlot> request_prefab(const std::string& path);
    /// Distinct prefab files something holds now (`perf.assets`, as the Rust build counts them).
    [[nodiscard]] std::size_t loaded_prefab_count() const;
    /// The texture of a PNG or JPEG file; `state` turns Ready or Failed on a later `update`.
    [[nodiscard]] std::shared_ptr<TextureAsset> request_texture(const std::string& path);

    /// The files of the textures somebody holds.
    [[nodiscard]] std::vector<std::string> texture_paths() const;
    /// Reads a held texture's file again: its `version` rises when the new pixels are in. A file that cannot be read
    /// keeps the old pixels (the reason is a warning of `update`).
    void reload_texture(const std::string& path);
    /// The held texture of `path`, or null.
    [[nodiscard]] std::shared_ptr<TextureAsset> held_texture(const std::string& path) const;

    /// Takes what finished. Returns the warnings to log.
    [[nodiscard]] std::vector<std::string> update();

private:
    void finish_model(ModelSlot& slot, AssetResult& result);

    std::unique_ptr<AssetBackend> backend_;
    bool has_file_system_;
    std::uint64_t last_ticket_ = 0;
    /// Textures that changed on disk while they were still loading.
    std::set<std::string> reload_after_load_{};
    using Loading =
        std::variant<std::shared_ptr<ModelSlot>, std::shared_ptr<TextureAsset>, std::shared_ptr<PrefabSlot>>;
    std::map<std::uint64_t, Loading> loading_;
    std::map<std::string, std::weak_ptr<ModelSlot>> loading_models_;
    std::map<std::string, std::weak_ptr<const ModelData>> models_;
    std::map<std::string, std::weak_ptr<TextureAsset>> textures_;
    std::map<std::string, std::weak_ptr<PrefabSlot>> prefabs_;
};

}  // namespace retreat::engine_assets
