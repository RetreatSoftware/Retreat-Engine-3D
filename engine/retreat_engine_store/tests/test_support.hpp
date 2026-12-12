// Helpers shared by the store tests: read a file, a fresh temporary folder, golden JSON.
#pragma once

#include <gtest/gtest.h>

#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>

#include "retreat_engine_store/json_text.hpp"

namespace retreat::engine_store::testing_support {

// The value of a successful read that found something (the test has checked both before).
template <typename T, typename E>
const T& present(const std::expected<std::optional<T>, E>& result) {
    const auto& inner = result.value();
    if (!inner.has_value()) {
        throw std::logic_error("present(): the read found nothing");
    }
    return *inner;
}

inline std::string read_all(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    EXPECT_TRUE(stream.good()) << "cannot open " << file.string();
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

// A golden file's JSON (parsed with the library's own parser; the goldens are pretty-printed serde output).
inline Json read_golden(const std::filesystem::path& file) {
    const std::string text = read_all(file);
    auto parsed = parse_json_text(text);
    EXPECT_TRUE(parsed.has_value()) << file.string() << ": " << (parsed ? "" : parsed.error().message);
    return parsed ? *parsed : Json();
}

// A fresh empty folder under the system temp folder, removed at the end of the test.
class TempDirectory {
public:
    explicit TempDirectory(const std::string& name) {
        static int counter = 0;
        path_ = std::filesystem::temp_directory_path() /
                ("retreat_store_" + name + "_" + std::to_string(++counter) + "_" +
                 std::to_string(
                     std::hash<std::string>{}(name + std::to_string(reinterpret_cast<std::uintptr_t>(&counter)))));
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }
    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;
    // NOLINTNEXTLINE(bugprone-exception-escape): the error_code overload of remove_all does not throw
    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }
    [[nodiscard]] const std::filesystem::path& path() const {
        return path_;
    }

private:
    std::filesystem::path path_;
};

}  // namespace retreat::engine_store::testing_support
