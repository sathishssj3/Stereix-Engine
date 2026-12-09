#pragma once
// DX12UpscalerObserver — Read-only runtime diagnostic probe for Streamline (DLSS / DLSS-G)
// and FidelityFX (FSR) modules + depth/color shader-readability flags.
// Never mutates upscaler state or assumes camera matrices are exposed.

#include <d3d12.h>
#include <cstdint>

namespace vrinject {

struct UpscalerProbeReport {
    bool streamlineLoaded = false;
    bool streamlineDlssGLoaded = false; // DLSS Frame Generation warning flag for VR
    bool streamlineHasSetConstants = false;
    bool streamlineHasSetTagForFrame = false;
    bool streamlineHasEvaluateFeature = false;
    bool fidelityFxLoaded = false;
    bool fidelityFxHasDispatch = false;
    bool depthHasDenyShaderResource = false;
    DXGI_FORMAT lastObservedDepthFormat = DXGI_FORMAT_UNKNOWN;
};

class DX12UpscalerObserver {
public:
    DX12UpscalerObserver() = default;
    ~DX12UpscalerObserver() = default;

    // Read-only module/export inspection (safe to call periodically or on init)
    UpscalerProbeReport ProbeLoadedModules();

    // Records observed depth resource flags for live diagnostics
    void ObserveDepthResource(ID3D12Resource* depthResource);

    const UpscalerProbeReport& GetLastReport() const { return m_report; }

private:
    UpscalerProbeReport m_report{};
    bool m_loggedSummary = false;
};

} // namespace vrinject
