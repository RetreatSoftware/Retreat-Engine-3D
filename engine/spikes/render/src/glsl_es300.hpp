// Turns the GLSL ES 3.10 that Tint writes into the GLSL ES 3.00 that WebGL2 compiles.
// Pure text rewriting, so it is tested natively. What differs, as observed in Tint's output:
// the version line, `binding = n` on uniform blocks (WebGL2 binds them from the program), and
// `location` qualifiers on the values passed from vertex to fragment (3.00 matches them by name).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace retreat_spike_render {

struct UniformBlock {
    std::string name;
    std::uint32_t binding = 0;  // the WGSL binding it had
};

struct GlslEs300 {
    std::string source;
    std::vector<UniformBlock> uniform_blocks;
};

[[nodiscard]] GlslEs300 to_glsl_es300(const std::string& tint_glsl);

}  // namespace retreat_spike_render
