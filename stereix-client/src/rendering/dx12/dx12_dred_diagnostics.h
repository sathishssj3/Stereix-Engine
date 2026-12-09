#pragma once
// DX12DredDiagnostics — Opt-in DRED diagnostics, symbolic device-removed decoder,
// and live IDXGIAdapter3 VRAM budget/usage telemetry (dedicated + shared).
// Owned by DX12GraphicsBackend (ZERO singletons).

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstdint>

namespace vrinject {

struct Dx12VramTelemetry {
    uint64_t dedicatedUsageBytes = 0;
    uint64_t dedicatedBudgetBytes = 0;
    uint64_t sharedUsageBytes = 0;
    uint64_t sharedBudgetBytes = 0;
    bool valid = false;
};

class DX12DredDiagnostics {
public:
    DX12DredDiagnostics() = default;
    ~DX12DredDiagnostics() = default;

    // Must be called BEFORE device creation when configured (safe no-op if already created or unsupported)
    static void EnableDredIfConfigured(bool enableDred);

    // Symbolic decoder for GetDeviceRemovedReason() and DXGI failure HRESULTs
    static const char* DecodeDeviceRemovedReason(HRESULT hr);

    bool Initialize(ID3D12Device* device);
    void Shutdown();

    Dx12VramTelemetry QueryVramTelemetry() const;
    void LogDeviceRemovedDiagnostics(ID3D12Device* device, const char* contextTag) const;

private:
    Microsoft::WRL::ComPtr<IDXGIAdapter3> m_adapter3;
};

} // namespace vrinject
