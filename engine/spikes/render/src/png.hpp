// PNG encoding of a readback, shared by the native file and the browser's data URL.
#pragma once

#include <cstdint>
#include <vector>

#include "retreat_spike_render/gpu_device.hpp"

namespace retreat_spike_render {

/// Empty when the pixels are empty or encoding fails.
[[nodiscard]] std::vector<std::uint8_t> encode_png(const Pixels& pixels);

}  // namespace retreat_spike_render
