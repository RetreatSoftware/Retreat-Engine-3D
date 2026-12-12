#include "retreat_engine_gpu/png.hpp"

#include <stb_image_write.h>

namespace retreat::engine_gpu {

std::vector<std::uint8_t> encode_png(const Pixels& pixels) {
    std::vector<std::uint8_t> out;
    if (pixels.rgba.empty()) {
        return out;
    }
    const auto append = [](void* context, void* data, int size) {
        auto* bytes = static_cast<std::vector<std::uint8_t>*>(context);
        const auto* start = static_cast<const std::uint8_t*>(data);
        bytes->insert(bytes->end(), start, start + size);
    };
    const int width = static_cast<int>(pixels.width);
    if (stbi_write_png_to_func(append, &out, width, static_cast<int>(pixels.height), 4, pixels.rgba.data(),
                               width * 4) == 0) {
        out.clear();
    }
    return out;
}

}  // namespace retreat::engine_gpu
