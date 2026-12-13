// Loading without blocking a frame: the platform's AssetBackend does the work (a thread natively, fetch in the
// browser), the AssetServer resource hands out and caches the results by path. The caches hold weak pointers only:
// an asset lives as long as an entity (or a load) uses it.
#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "retreat_engine_assets/asset_path.hpp"
#include "retreat_engine_assets/loading.hpp"

namespace retreat::engine_assets {

enum class AssetKind : std::uint8_t { Model, Texture };

struct AssetRequest {
    std::uint64_t ticket = 0;
    AssetKind kind = AssetKind::Model;
    std::string path{};
};

struct AssetResult {
    std::uint64_t ticket = 0;
    std::expected<std::variant<ImportedModel, std::shared_ptr<TextureAsset>>, std::string> loaded;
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
    std::shared_ptr<const ModelData> data{};
};

/// A resource.
class AssetServer {  // NOLINT(bugprone-exception-escape): MSVC's std::map allocates when moved
public:
    AssetServer(std::unique_ptr<AssetBackend> backend, bool has_file_system)
        : backend_(std::move(backend)), has_file_system_(has_file_system) {}

    [[nodiscard]] bool has_file_system() const {
        return has_file_system_;
    }

    [[nodiscard]] std::shared_ptr<ModelSlot> request_model(const std::string& path);
    /// The texture of a PNG or JPEG file; `state` turns Ready or Failed on a later `update`.
    [[nodiscard]] std::shared_ptr<TextureAsset> request_texture(const std::string& path);

    /// Takes what finished. Returns the warnings to log.
    [[nodiscard]] std::vector<std::string> update();

private:
    void finish_model(ModelSlot& slot, AssetResult& result);

    std::unique_ptr<AssetBackend> backend_;
    bool has_file_system_;
    std::uint64_t last_ticket_ = 0;
    std::map<std::uint64_t, std::variant<std::shared_ptr<ModelSlot>, std::shared_ptr<TextureAsset>>> loading_;
    std::map<std::string, std::weak_ptr<ModelSlot>> loading_models_;
    std::map<std::string, std::weak_ptr<const ModelData>> models_;
    std::map<std::string, std::weak_ptr<TextureAsset>> textures_;
};

}  // namespace retreat::engine_assets
