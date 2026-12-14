// Ports of the tests in asset_paths.rs.
#include "retreat_engine_core/asset_paths.hpp"

#include <gtest/gtest.h>

#include <array>

namespace retreat::engine_core {
namespace {

constexpr std::array<std::string_view, 2> model = {"glb", "gltf"};

TEST(AssetPaths, relative_paths_point_into_the_asset_folder) {
    EXPECT_EQ(resolve_asset_location("models/Fox.glb", "glTF model", model, true).value(),
              (AssetLocation{.kind = AssetLocation::Kind::AssetFolder, .path = "models/Fox.glb"}));
    EXPECT_EQ(resolve_asset_location("models\\Tree.GLTF", "glTF model", model, false).value(),
              (AssetLocation{.kind = AssetLocation::Kind::AssetFolder, .path = "models/Tree.GLTF"}));
}

TEST(AssetPaths, absolute_paths_work_only_with_a_file_system) {
#ifdef _WIN32
    constexpr std::string_view absolute = "C:/art/tree.glb";
#else
    constexpr std::string_view absolute = "/art/tree.glb";
#endif
    EXPECT_EQ(resolve_asset_location(absolute, "glTF model", model, true).value().kind,
              AssetLocation::Kind::AbsoluteFile);
    const auto refused = resolve_asset_location(absolute, "glTF model", model, false);
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(refused.error().message.find("browser has no file system"), std::string::npos);
}

TEST(AssetPaths, paths_leaving_the_asset_folder_are_rejected) {
    const auto refused = resolve_asset_location("../secrets/x.glb", "glTF model", model, true);
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(refused.error().message.find("leaves the assets folder"), std::string::npos);
}

TEST(AssetPaths, wrong_extensions_are_rejected_with_the_kind_and_the_list) {
    constexpr std::array<std::string_view, 1> png = {"png"};
    EXPECT_EQ(resolve_asset_location("a/b.jpg", "PNG texture", png, true).error().message,
              "`a/b.jpg` is not a PNG texture; the file name must end in .png");
    for (const std::string_view path : {"models/Fox.fbx", "models/Fox", "notes.txt"}) {
        EXPECT_NE(resolve_asset_location(path, "glTF model", model, true).error().message.find("is not a glTF model"),
                  std::string::npos)
            << path;
    }
}

TEST(AssetPaths, the_folder_beside_ignores_a_trailing_separator) {
    EXPECT_EQ(folder_beside("x/assets", licensed_folder).generic_string(), "x/assets_licensed");
    EXPECT_EQ(folder_beside("x/assets/", licensed_folder).generic_string(), "x/assets_licensed");
}

}  // namespace
}  // namespace retreat::engine_core
