// PNG encoding of a readback, shared by the native file and the browser's data URL.
#pragma once

#include <cstdint>
#include <vector>

#include "retreat_engine_gpu/gpu_device.hpp"

namespace retreat::engine_gpu {

/// Empty when the pixels are empty or encoding fails.
[[nodiscard]] std::vector<std::uint8_t> encode_png(const Pixels& pixels);

}  // namespace retreat::engine_gpu
