// What a path written inside a glTF file means. Pure. (What a command may name: engine_core/asset_paths.hpp.)
#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace retreat::engine_assets {

/// A `uri` found inside the file at `file` (`../palette/a.png` in `models/x/y.glb`): percent-decoded, taken from the
/// file's folder and normalized. `..` may be used as long as the result stays inside the asset folder (for a
/// relative `file`).
[[nodiscard]] std::expected<std::string, std::string> resolve_uri(std::string_view file, std::string_view uri);

}  // namespace retreat::engine_assets
