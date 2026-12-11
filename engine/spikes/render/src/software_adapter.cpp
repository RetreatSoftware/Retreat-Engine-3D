// Dawn answers `forceFallbackAdapter` with nothing on D3D12 (BackendD3D.cpp), so the software
// adapter is picked from Dawn's own list: the one of type CPU. This needs Dawn's C++ API.
#include "software_adapter.hpp"

#include <dawn/native/DawnNative.h>

namespace retreat_spike_render {

SoftwareAdapter create_software_adapter() {
    const wgpu::InstanceFeatureName timed_wait = wgpu::InstanceFeatureName::TimedWaitAny;
    wgpu::InstanceDescriptor descriptor{};
    descriptor.requiredFeatureCount = 1;
    descriptor.requiredFeatures = &timed_wait;
    const dawn::native::Instance native(reinterpret_cast<const WGPUInstanceDescriptor*>(&descriptor));  // NOLINT

    wgpu::RequestAdapterOptions options{};
    options.backendType = wgpu::BackendType::D3D12;
    SoftwareAdapter out;
    for (const dawn::native::Adapter& adapter : native.EnumerateAdapters(&options)) {
        WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
        wgpuAdapterGetInfo(adapter.Get(), &info);
        const bool software = info.adapterType == WGPUAdapterType_CPU;
        wgpuAdapterInfoFreeMembers(info);
        if (software) {
            out.adapter = adapter.Get();
            wgpuAdapterAddRef(out.adapter);
            break;
        }
    }
    out.instance = native.Get();
    wgpuInstanceAddRef(out.instance);
    return out;
}

}  // namespace retreat_spike_render
