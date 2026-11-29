#include "rendering/dx12/dx12_dred_diagnostics.h"
#include "core/logger.h"
#include <cstdio>

namespace vrinject {

void DX12DredDiagnostics::EnableDredIfConfigured(bool enableDred) {
    if (!enableDred) return;
#ifdef __ID3D12DeviceRemovedExtendedDataSettings_INTERFACE_DEFINED__
    Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedDataSettings> dredSettings;
    HRESULT hr = D3D12GetDebugInterface(IID_PPV_ARGS(&dredSettings));
    if (SUCCEEDED(hr) && dredSettings) {
        dredSettings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        dredSettings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        LOG_INFO("DX12DredDiagnostics: DRED AutoBreadcrumbs + PageFaultReporting enabled.");
    } else {
        LOG_DEBUG("DX12DredDiagnostics: DRED interface unavailable (hr=0x%08X) — continuing without DRED.",
                  static_cast<unsigned>(hr));
    }
#endif
}

const char* DX12DredDiagnostics::DecodeDeviceRemovedReason(HRESULT hr) {
    switch (hr) {
        case S_OK: return "S_OK";
        case DXGI_ERROR_DEVICE_HUNG: return "DXGI_ERROR_DEVICE_HUNG (0x887A0006)";
        case DXGI_ERROR_DEVICE_REMOVED: return "DXGI_ERROR_DEVICE_REMOVED (0x887A0005)";
        case DXGI_ERROR_DEVICE_RESET: return "DXGI_ERROR_DEVICE_RESET (0x887A0007)";
        case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return "DXGI_ERROR_DRIVER_INTERNAL_ERROR (0x887A0020)";
        case DXGI_ERROR_INVALID_CALL: return "DXGI_ERROR_INVALID_CALL (0x887A0001)";
        case DXGI_ERROR_ACCESS_DENIED: return "DXGI_ERROR_ACCESS_DENIED (0x887A002B)";
        case E_OUTOFMEMORY: return "E_OUTOFMEMORY (0x8007000E)";
        default: return "UNKNOWN_DXGI_ERROR";
    }
}

bool DX12DredDiagnostics::Initialize(ID3D12Device* device) {
    m_adapter3.Reset();
    if (!device) return false;

    LUID luid = device->GetAdapterLuid();
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) {
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter))) || !adapter) {
        return false;
    }

    if (FAILED(adapter.As(&m_adapter3)) || !m_adapter3) {
        return false;
    }

    Dx12VramTelemetry snap = QueryVramTelemetry();
    if (snap.valid) {
        LOG_INFO("DX12DredDiagnostics: Adapter VRAM telemetry ready (Dedicated: %.1f / %.1f MB, Shared: %.1f MB).",
                 static_cast<double>(snap.dedicatedUsageBytes) / (1024.0 * 1024.0),
                 static_cast<double>(snap.dedicatedBudgetBytes) / (1024.0 * 1024.0),
                 static_cast<double>(snap.sharedUsageBytes) / (1024.0 * 1024.0));
    }
    return true;
}

void DX12DredDiagnostics::Shutdown() {
    m_adapter3.Reset();
}

Dx12VramTelemetry DX12DredDiagnostics::QueryVramTelemetry() const {
    Dx12VramTelemetry out{};
    if (!m_adapter3) return out;

    DXGI_QUERY_VIDEO_MEMORY_INFO localInfo{};
    if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &localInfo))) {
        out.dedicatedUsageBytes = localInfo.CurrentUsage;
        out.dedicatedBudgetBytes = localInfo.Budget;
        out.valid = true;
    }

    DXGI_QUERY_VIDEO_MEMORY_INFO nonLocalInfo{};
    if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonLocalInfo))) {
        out.sharedUsageBytes = nonLocalInfo.CurrentUsage;
        out.sharedBudgetBytes = nonLocalInfo.Budget;
    }
    return out;
}

void DX12DredDiagnostics::LogDeviceRemovedDiagnostics(ID3D12Device* device, const char* contextTag) const {
    if (!device) return;
    HRESULT reason = device->GetDeviceRemovedReason();
    if (reason == S_OK) return;

    LOG_ERROR("DX12DredDiagnostics [%s]: DeviceRemovedReason = %s (0x%08X)",
              contextTag ? contextTag : "DX12",
              DecodeDeviceRemovedReason(reason),
              static_cast<unsigned>(reason));

#ifdef __ID3D12DeviceRemovedExtendedData_INTERFACE_DEFINED__
    Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedData> dred;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dred))) && dred) {
        D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT breadcrumbs{};
        if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&breadcrumbs))) {
            const D3D12_AUTO_BREADCRUMB_NODE* node = breadcrumbs.pHeadAutoBreadcrumbNode;
            int nodeCount = 0;
            while (node && nodeCount < 8) {
                uint32_t lastCompleted = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0u;
                LOG_ERROR("  DRED Breadcrumb[%d]: cmdList='%S' queue='%S' count=%u completed=%u",
                          nodeCount,
                          node->pCommandListDebugNameW ? node->pCommandListDebugNameW : L"<unnamed>",
                          node->pCommandQueueDebugNameW ? node->pCommandQueueDebugNameW : L"<unnamed>",
                          node->BreadcrumbCount,
                          lastCompleted);
                node = node->pNext;
                ++nodeCount;
            }
        }

        D3D12_DRED_PAGE_FAULT_OUTPUT pageFault{};
        if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&pageFault)) && pageFault.PageFaultVA != 0) {
            LOG_ERROR("  DRED PageFaultVA: 0x%016llX", static_cast<unsigned long long>(pageFault.PageFaultVA));
            const D3D12_DRED_ALLOCATION_NODE* alloc = pageFault.pHeadRecentFreedAllocationNode;
            int freedCount = 0;
            while (alloc && freedCount < 6) {
                LOG_ERROR("    RecentFreed[%d]: '%S' type=%d",
                          freedCount,
                          alloc->ObjectNameW ? alloc->ObjectNameW : L"<unnamed>",
                          static_cast<int>(alloc->AllocationType));
                alloc = alloc->pNext;
                ++freedCount;
            }
        }
    }
#endif
}

} // namespace vrinject
