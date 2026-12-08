#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

namespace vrinject {

// Phase 0.5: Zero-persistent-VRAM one-shot DX12 readback + WIC PNG exporter.
// Allocates temporary D3D12_HEAP_TYPE_READBACK buffers (system RAM) only on the
// single frame triggered by Ctrl+F10 or vrinject.json debugDumpEyeTextures=true,
// saves full-res PNGs + 512x512 1:1 center crops, logs all paths, and releases immediately.
class DX12DebugDumpCapture {
public:
    struct PlaneReadback {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 totalBytes = 0;
        DXGI_FORMAT originalFormat = DXGI_FORMAT_UNKNOWN;
        uint32_t width = 0;
        uint32_t height = 0;
        bool valid = false;
    };

    bool PrepareAndRecordCopy(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* cmdList,
        ID3D12Resource* srcResource,
        PlaneReadback& outPlane);

    bool SaveAllPngs(
        const std::string& dumpDir,
        bool eyesAreLinear,
        bool depthIsReversedZ,
        float nearPlane,
        float farPlane);

    PlaneReadback leftEye;
    PlaneReadback rightEye;
    PlaneReadback gameColor;
    PlaneReadback gameDepth;
};

} // namespace vrinject
