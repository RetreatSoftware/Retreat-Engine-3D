// Ported from crates/retreat_engine/src/asset_paths.rs, plus the file-relative URI rule of glTF.
#include "retreat_engine_assets/asset_path.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string_view>

namespace retreat::engine_assets {
namespace {

TEST(AssetPath, a_uri_is_relative_to_its_file_and_stays_in_the_root) {
    EXPECT_EQ(resolve_uri("models/mines/rock.glb", "../palette/my%20palette.png").value_or("?"),
              "models/palette/my palette.png");
    EXPECT_FALSE(resolve_uri("rock.glb", "../palette.png"));
    EXPECT_FALSE(resolve_uri("models/rock.glb", "https://example.com/palette.png"));
}

}  // namespace
}  // namespace retreat::engine_assets
