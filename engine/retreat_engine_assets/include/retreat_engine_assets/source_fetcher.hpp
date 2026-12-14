// The app's asset source (`engine_core::AssetSource`, the browser's `fetch`) as this library's Fetcher, so models and
// textures are downloaded the same way sounds are.
#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include "retreat_engine_assets/fetch_backend.hpp"
#include "retreat_engine_core/asset_source.hpp"

namespace retreat::engine_assets {

class SourceFetcher : public Fetcher {
public:
    /// `source` is owned by the app's `engine_core::Assets` resource and outlives this.
    explicit SourceFetcher(engine_core::AssetSource& source) : source_(source) {}

    void start(std::uint64_t id, const std::string& path) override {
        waiting_.emplace_back(id, source_.load({.kind = engine_core::AssetLocation::Kind::AssetFolder, .path = path}));
    }

    [[nodiscard]] std::vector<Fetched> poll() override {
        std::vector<Fetched> done;
        std::erase_if(waiting_, [&done](const auto& entry) {
            const auto& [id, load] = entry;
            if (!load->result) {
                return false;
            }
            const auto& result = *load->result;
            if (!result) {
                done.push_back(
                    {.id = id,
                     .bytes = std::unexpected(ReadError(
                         result.error().message, result.error().code == engine_core::AssetErrorCode::NotFound))});
                return true;
            }
            Bytes bytes(result->size());
            std::ranges::transform(*result, bytes.begin(),
                                   [](std::byte byte) { return static_cast<Bytes::value_type>(byte); });
            done.push_back({.id = id, .bytes = std::move(bytes)});
            return true;
        });
        return done;
    }

private:
    engine_core::AssetSource& source_;  // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members): not owned
    std::vector<std::pair<std::uint64_t, std::shared_ptr<engine_core::AssetLoad>>> waiting_;
};

}  // namespace retreat::engine_assets
