#include <stb_image.h>

#include <atomic>
#include <memory>

#include "retreat_engine_assets/loading.hpp"

namespace retreat::engine_assets {

std::uint64_t next_asset_id() {
    // Not simulation state: ids only key caches.
    static std::atomic<std::uint64_t> last{0};
    return ++last;
}

std::expected<std::shared_ptr<TextureAsset>, std::string> decode_texture(std::span<const std::uint8_t> bytes,
                                                                         std::string_view label, std::string& warning) {
    int width = 0;
    int height = 0;
    int channels = 0;
    const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4),
        &stbi_image_free);
    if (pixels == nullptr) {
        return std::unexpected("`" + std::string(label) + "` is not a readable PNG or JPEG image (" +
                               stbi_failure_reason() + ")");
    }
    const auto w = static_cast<std::uint32_t>(width);
    const auto h = static_cast<std::uint32_t>(height);
    auto texture = std::make_shared<TextureAsset>();
    texture->levels = engine_gpu::mip_chain(w, h, std::span(pixels.get(), std::size_t{w} * h * 4));
    std::size_t drop = 0;
    while (drop + 1 < texture->levels.size() && (texture->levels[drop].width > engine_gpu::max_texture_size ||
                                                 texture->levels[drop].height > engine_gpu::max_texture_size)) {
        ++drop;
    }
    if (drop > 0) {
        texture->levels.erase(texture->levels.begin(), texture->levels.begin() + static_cast<std::ptrdiff_t>(drop));
        warning = "texture `" + std::string(label) + "` is " + std::to_string(w) + "x" + std::to_string(h) +
                  ", over the " + std::to_string(engine_gpu::max_texture_size) + " px limit; drawn at " +
                  std::to_string(texture->levels.front().width) + "x" + std::to_string(texture->levels.front().height);
    }
    texture->state = AssetState::Ready;
    texture->version = 1;
    return texture;
}

}  // namespace retreat::engine_assets
