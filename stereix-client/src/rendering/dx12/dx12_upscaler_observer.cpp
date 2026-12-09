#include "rendering/dx12/dx12_upscaler_observer.h"
#include "core/logger.h"
#include <windows.h>

namespace vrinject {

UpscalerProbeReport DX12UpscalerObserver::ProbeLoadedModules() {
    UpscalerProbeReport r = m_report;

    HMODULE hSl = GetModuleHandleA("sl.interposer.dll");
    r.streamlineLoaded = (hSl != nullptr);
    if (hSl) {
        r.streamlineHasSetConstants = (GetProcAddress(hSl, "slSetConstants") != nullptr);
        r.streamlineHasSetTagForFrame = (GetProcAddress(hSl, "slSetTagForFrame") != nullptr);
        r.streamlineHasEvaluateFeature = (GetProcAddress(hSl, "slEvaluateFeature") != nullptr);
    }

    r.streamlineDlssGLoaded = (GetModuleHandleA("sl.dlss_g.dll") != nullptr);

    HMODULE hFfx = GetModuleHandleA("amd_fidelityfx_dx12.dll");
    if (!hFfx) hFfx = GetModuleHandleA("ffx_fsr2_api_dx12_x64.dll");
    if (!hFfx) hFfx = GetModuleHandleA("amd_fidelityfx_upscaler_dx12.dll");
    r.fidelityFxLoaded = (hFfx != nullptr);
    if (hFfx) {
        r.fidelityFxHasDispatch = (GetProcAddress(hFfx, "ffxDispatch") != nullptr);
    }

    m_report = r;

    if (!m_loggedSummary && (r.streamlineLoaded || r.fidelityFxLoaded)) {
        m_loggedSummary = true;
        LOG_INFO("DX12UpscalerObserver: Streamline=%d (SetConstants=%d, SetTag=%d, Eval=%d, DLSS-G=%d) | FidelityFX=%d (ffxDispatch=%d)",
                 r.streamlineLoaded ? 1 : 0,
                 r.streamlineHasSetConstants ? 1 : 0,
                 r.streamlineHasSetTagForFrame ? 1 : 0,
                 r.streamlineHasEvaluateFeature ? 1 : 0,
                 r.streamlineDlssGLoaded ? 1 : 0,
                 r.fidelityFxLoaded ? 1 : 0,
                 r.fidelityFxHasDispatch ? 1 : 0);
        if (r.streamlineDlssGLoaded) {
            LOG_WARN("DX12UpscalerObserver: NVIDIA DLSS Frame Generation (sl.dlss_g.dll) detected — disable Frame Generation in-game for stable VR stereo pacing.");
        }
    }

    return m_report;
}

void DX12UpscalerObserver::ObserveDepthResource(ID3D12Resource* depthResource) {
    if (!depthResource) return;
    __try {
        D3D12_RESOURCE_DESC desc = depthResource->GetDesc();
        m_report.lastObservedDepthFormat = desc.Format;
        m_report.depthHasDenyShaderResource = (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

} // namespace vrinject
