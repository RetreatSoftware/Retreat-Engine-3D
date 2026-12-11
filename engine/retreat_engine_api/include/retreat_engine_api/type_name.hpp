// A readable, greppable type name for error messages (never for logic: not stable across compilers).
#pragma once

#include <string_view>

namespace retreat::engine_api {

// "retreat::engine_api::FixedTime". Relies on clang's `__PRETTY_FUNCTION__` format "... [T = <name>]",
// which clang-cl and Emscripten both give (a test pins it).
template <class T>
[[nodiscard]] std::string_view type_name() {
    const std::string_view pretty = __PRETTY_FUNCTION__;
    constexpr std::string_view marker = "T = ";
    const std::size_t begin = pretty.find(marker);
    const std::size_t end = pretty.rfind(']');
    if (begin == std::string_view::npos || end == std::string_view::npos || end < begin + marker.size()) {
        return pretty;
    }
    return pretty.substr(begin + marker.size(), end - begin - marker.size());
}

}  // namespace retreat::engine_api
