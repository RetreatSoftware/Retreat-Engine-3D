// Which file of the web build a request gets. Ports the tests of
// crates/retreat_engine/src/platform/native_web_server.rs about paths, Brotli and content types.
#include "retreat_engine_net/web_files.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

namespace retreat::engine_net {
namespace {

TEST(WebFiles, paths_stay_inside_the_site) {
    EXPECT_EQ(site_path("/"), "index.html");
    EXPECT_EQ(site_path("/assets/models/Fox.glb"), "assets/models/Fox.glb");
    for (const char* bad :
         {"", "x", "//x", "/../x", "/a/../x", "/a//b", "/a/", "/./x", "/a\\b", "/C:/x", "/x. ", "/x./y", "/a\nb"}) {
        EXPECT_FALSE(site_path(bad).has_value()) << bad;
    }
}

TEST(WebFiles, an_encoding_is_accepted_unless_refused) {
    EXPECT_TRUE(accepts_encoding("gzip, deflate, br", "br"));
    EXPECT_TRUE(accepts_encoding("BR;q=0.5", "br"));
    EXPECT_TRUE(accepts_encoding("*", "br"));
    EXPECT_FALSE(accepts_encoding("gzip, deflate", "br"));
    EXPECT_FALSE(accepts_encoding("br;q=0, gzip", "br"));
    EXPECT_FALSE(accepts_encoding("", "br"));
}

TEST(WebFiles, the_best_accepted_copy_is_served_with_the_files_type) {
    // Its own folder: sessions and the check queue run this test at once.
    static int anchor = 0;
    const auto root =
        std::filesystem::temp_directory_path() /
        ("retreat_web_files_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
         std::to_string(std::hash<const void*>{}(&anchor) % 1'000'003));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const auto write = [&root](const char* name, const char* text) {
        std::ofstream(root / name, std::ios::binary) << text;
    };
    write("app.wasm", "plain");
    write("app.wasm.br", "brotli");
    write("app.wasm.gz", "gzip");
    write("index.html", "page");
    const std::string folder = root.string();

    // Status, bytes and headers of one request; "missing" when there is no file.
    const auto served = [&folder](const char* path, const char* accepted) -> std::string {
        const auto file = open_web_file(folder, path, accepted);
        if (!file) {
            return "missing";
        }
        return file->bytes + " " + file->encoding + " " + file->content_type;
    };
    EXPECT_EQ(served("/app.wasm", "gzip, br"), "brotli br application/wasm");
    EXPECT_EQ(served("/app.wasm", "gzip, deflate"), "gzip gzip application/wasm");
    EXPECT_EQ(served("/app.wasm", ""), "plain  application/wasm");
    EXPECT_EQ(served("/", "br"), "page  text/html; charset=utf-8");
    EXPECT_EQ(served("/missing.js", "br"), "missing");
    EXPECT_EQ(served("/../x", "br"), "missing");
    std::filesystem::remove_all(root);
}

TEST(WebFiles, the_named_coding_beats_the_star_and_odd_bytes_are_refused) {
    EXPECT_FALSE(accepts_encoding("br;q=0, *", "br"));
    EXPECT_TRUE(accepts_encoding("gzip;q=0, *", "br"));
    EXPECT_FALSE(site_path("/\xff").has_value());
}

}  // namespace
}  // namespace retreat::engine_net
