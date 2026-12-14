// Turning file bytes into assets. Pure: the same code runs on the native loader thread, inline on the web after the
// files were fetched, and in tests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_assets/assets.hpp"

namespace retreat::engine_assets {

using Bytes = std::vector<std::uint8_t>;
struct ReadError {
    std::string message{};
    /// The file does not exist (as opposed to: exists but cannot be read).
    bool missing = false;

    ReadError(std::string text, bool is_missing = false) : message(std::move(text)), missing(is_missing) {}  // NOLINT
    ReadError(const char* text) : message(text) {}                                                           // NOLINT
};

/// Reads one file by normalized path (`licensed://` kept, see engine_core::asset_file_path); the error says why not.
using FileReader = std::function<std::expected<Bytes, ReadError>(const std::string& path)>;

/// PNG or JPEG bytes into a Ready texture with its mip chain. Levels larger than max_texture_size are dropped
/// (`warning` then says so).
[[nodiscard]] std::expected<std::shared_ptr<TextureAsset>, std::string> decode_texture(
    std::span<const std::uint8_t> bytes, std::string_view label, std::string& warning);

/// The files (normalized paths) a `.gltf`/`.glb` at `path` needs besides itself. The web fetches them before
/// importing.
[[nodiscard]] std::expected<std::vector<std::string>, std::string> gltf_dependencies(std::span<const std::uint8_t> file,
                                                                                     const std::string& path);

struct ImportedModel {
    std::shared_ptr<ModelData> model{};
    std::vector<std::string> warnings{};
};

/// Imports a glTF 2.0 file (scene 0). What the engine cannot draw is an error naming the file and the node, mesh or
/// material: morph targets, non-triangle primitives, normal / occlusion / metallic-roughness textures, required
/// extensions other than KHR_materials_emissive_strength.
[[nodiscard]] std::expected<ImportedModel, std::string> import_gltf(std::span<const std::uint8_t> file,
                                                                    const std::string& path, const FileReader& read);

}  // namespace retreat::engine_assets
