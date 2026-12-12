
#include "retreat_engine_gpu/gpu_device.hpp"

namespace retreat::engine_gpu {

void create_webgl2_device(const DeviceRequest& /*request*/, const DeviceReady& ready) {
    ready(nullptr, "WebGL2 exists only in the browser; natively the device is WebGPU (Dawn)");
}

}  // namespace retreat::engine_gpu
