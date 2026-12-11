// WARP, the software D3D12 adapter, for runs without a GPU (native only).
#pragma once

#include <webgpu/webgpu.h>

namespace retreat_spike_render {

struct SoftwareAdapter {
    WGPUInstance instance = nullptr;  // both are owned by the caller (release them)
    WGPUAdapter adapter = nullptr;    // null when the machine has none
};

[[nodiscard]] SoftwareAdapter create_software_adapter();

}  // namespace retreat_spike_render
