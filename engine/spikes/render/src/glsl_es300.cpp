#include "glsl_es300.hpp"

#include <regex>
#include <sstream>
#include <string_view>

namespace retreat_spike_render {
namespace {

// Tint names the values passed between the stages `tint_interstage_location<n>`.
constexpr std::string_view interstage = "tint_interstage_location";

}  // namespace

GlslEs300 to_glsl_es300(const std::string& tint_glsl) {
    static const std::regex binding_line(R"(^layout\(binding = (\d+), std140\)\s*$)");
    static const std::regex block_line(R"(^uniform (\w+) \{)");
    static const std::regex location_qualifier(R"(^layout\(location = \d+\) )");

    GlslEs300 out;
    std::istringstream lines(tint_glsl);
    std::string line;
    int pending_binding = -1;
    while (std::getline(lines, line)) {
        std::smatch match;
        if (line.starts_with("#version ")) {
            line = "#version 300 es";
        } else if (std::regex_match(line, match, binding_line)) {
            pending_binding = std::stoi(match[1]);
            line = "layout(std140)";
        } else if (pending_binding >= 0 && std::regex_search(line, match, block_line)) {
            out.uniform_blocks.push_back({.name = match[1], .binding = static_cast<std::uint32_t>(pending_binding)});
            pending_binding = -1;
        } else if (line.find(interstage) != std::string::npos) {
            line = std::regex_replace(line, location_qualifier, "");
        }
        out.source += line;
        out.source += '\n';
    }
    return out;
}

}  // namespace retreat_spike_render
