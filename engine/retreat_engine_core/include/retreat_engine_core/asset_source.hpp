// Where asset bytes come from, so the engine libraries never touch files or the network. The platform layer provides
// one (native: files, read at once; browser: `fetch`, on a later frame); tests provide a fake.
#pragma once

#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "retreat_engine_core/asset_paths.hpp"

namespace retreat::engine_core {

// One load. `result` is empty until it finished; the error says what went wrong and where it looked.
struct AssetLoad {
    std::optional<std::expected<std::vector<std::byte>, AssetError>> result;
};

class AssetSource {
public:
    AssetSource() = default;
    AssetSource(const AssetSource&) = delete;
    AssetSource& operator=(const AssetSource&) = delete;
    AssetSource(AssetSource&&) = delete;
    AssetSource& operator=(AssetSource&&) = delete;
    virtual ~AssetSource() = default;

    // Starts loading; never null. A result may be there at once.
    [[nodiscard]] virtual std::shared_ptr<AssetLoad> load(const AssetLocation& location) = 0;
};

// The resource.
struct Assets {
    // Null: this app cannot load assets.
    std::unique_ptr<AssetSource> source;
};

}  // namespace retreat::engine_core
