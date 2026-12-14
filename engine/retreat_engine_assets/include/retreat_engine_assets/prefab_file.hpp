// The `.prefab.json` file (port of the parsing half of `prefab.rs`): a building or prop made of many glTF parts.
// `{"bounds_min": [x, y, z], "bounds_max": [x, y, z], "parts": [{"model": "../meshes/a.gltf",
// "translation": [x, y, z], "rotation": [x, y, z, w], "scale": [x, y, z]}]}` in metres, Y up. A part's `model` is
// relative to the prefab file. Other keys (`_doc`) are ignored, as in Rust. Pure.
#pragma once

#include <array>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "retreat_engine_api/transform.hpp"
#include "retreat_engine_assets/loading.hpp"

namespace retreat::engine_assets {

inline constexpr std::string_view prefab_file_suffix = ".prefab.json";

struct PrefabPartFile {
    std::string model{};
    std::array<float, 3> translation{};
    std::array<float, 4> rotation{0.0F, 0.0F, 0.0F, 1.0F};  // x, y, z, w
    std::array<float, 3> scale{1.0F, 1.0F, 1.0F};

    [[nodiscard]] engine_api::Transform transform() const;
};

struct PrefabFile {
    std::array<float, 3> bounds_min{};
    std::array<float, 3> bounds_max{};
    std::vector<PrefabPartFile> parts{};
};

/// Reads and checks a prefab file. The error names the part and says what is wrong.
[[nodiscard]] std::expected<PrefabFile, std::string> parse_prefab_file(std::span<const std::uint8_t> bytes);

}  // namespace retreat::engine_assets
